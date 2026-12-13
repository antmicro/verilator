// -*- mode: C++; c-file-style: "cc-mode" -*-
//*************************************************************************
// DESCRIPTION: Verilator: NFA-based multi-cycle SVA assertion evaluation
//
// Code available from: https://verilator.org
//
//*************************************************************************
//
// This program is free software; you can redistribute it and/or modify it
// under the terms of either the GNU Lesser General Public License Version 3
// or the Perl Artistic License Version 2.0.
// SPDX-FileCopyrightText: 2005-2026 Wilson Snyder
// SPDX-License-Identifier: LGPL-3.0-only OR Artistic-2.0
//
//*************************************************************************
// V3AssertNfa's Transformations:
//
//  - Convert multi-cycle SVA sequences/properties into NFA graphs.
//  - Attach inherited assertion clocks before moving sampled-value functions.
//  - Emit module-level state registers driven by AstAlways blocks.
//  - Replace converted assertions with combinational match/reject checks
//    so V3AssertPre sees no multi-cycle SExpr (unsupported ones fall through).
//
//  Members marked OWNED hold an AST tree this pass allocated and must delete;
//  they are not linked into the netlist.
//
//*************************************************************************

#include "V3PchAstNoMT.h"  // VL_MT_DISABLED_CODE_UNIT

#include "V3AssertNfa.h"

#include "V3Assert.h"
#include "V3Const.h"
#include "V3Graph.h"
#include "V3Stats.h"
#include "V3UniqueNames.h"

#include <limits>
#include <unordered_set>
#include <vector>

VL_DEFINE_DEBUG_FUNCTIONS;

//######################################################################
// NFA Graph Data Structures (V3Graph-derived per upstream convention)

namespace {

class SvaStateVertex;

// Per-vertex algorithm data, stored via V3GraphVertex::userp() during lowering
struct SvaVertexData final {
    AstVar* stateVarp = nullptr;  // NBA state register for this vertex
    AstVar* delayRingVarp = nullptr;  // Packed occupancy bits or per-slot match counts
    AstVar* delayRingHeadVarp
        = nullptr;  // Cached outgoing slot; isolates readers from in-place writes
    AstVar* delayRingIdxVarp = nullptr;  // Next slot written in delayRingVarp
    AstVar* delayRingLiveCountVarp = nullptr;  // Number of threads in delayRingVarp
    AstVar* delayRingWrappedVarp = nullptr;  // All slots written since the last clear
    AstVar* doneLVarp = nullptr;  // SAnd LHS done-latch
    AstVar* doneRVarp = nullptr;  // SAnd RHS done-latch
    AstNodeExpr* stateSigp = nullptr;  // Combinational state signal; OWNED during lowering
    AstNodeExpr* stateCountSigp = nullptr;  // Cover-sequence match count; OWNED during lowering
    AstNodeExpr* stateCountOverflowSigp = nullptr;  // Count overflow; OWNED during lowering
    std::vector<AstNodeExpr*> impliedGuardps;  // Guards holding whenever the vertex is active
    bool delayRingCounts = false;  // Ring slots hold cover-sequence match counts
    bool needsReg = false;  // True if vertex has incoming clocked edge
};

// NFA state vertex -- one per NFA position in the sequence evaluation
class SvaStateVertex final : public V3GraphVertex {
    VL_RTTI_IMPL(SvaStateVertex, V3GraphVertex)
public:
    // True if this is the sequence-match terminal vertex
    bool m_isMatch = false;
    // Temporal guards the vertex is checked against, owned by SvaGraph; IEEE 1800-2023 16.9.9
    std::vector<AstNodeExpr*> m_guardps;
    // Nonzero for a ring-buffer vertex for ## delays.
    bool m_isFixedDelayRing = false;
    unsigned m_delayRingSize = 0;  // Number of ring slots. Range: max-min+1.
    AstNodeExpr* m_delayRingClearCondp = nullptr;  // local RHS for pure-boolean range
    AstNodeExpr* m_delayRingAdvanceCondp = nullptr;  // Advance only when this condition holds
    bool m_replayAbortReject = false;  // Compressed repetition needs per-thread abort replay
    // OWNED; enclosing-abort fire condition clearing state or suppressing guard rejection
    AstNodeExpr* m_abortClearp = nullptr;
    // OWNED; reject-abort fire condition rejecting all represented live threads
    AstNodeExpr* m_abortRejectp = nullptr;
    // Liveness terminal (IEEE weak semantics): reject must not fire from this source
    bool m_isUnbounded = false;
    // Implication antecedent vertex: a dropped throughout guard ends the attempt without
    // a verdict, as a non-matching antecedent is vacuously true (IEEE 1800-2023 16.12.7)
    bool m_isAntecedent = false;
    // Temporal sequence AND combiner; IEEE 1800-2023 16.9.5
    bool m_isAndCombiner = false;
    SvaStateVertex* m_andLhsTermp = nullptr;  // LHS sub-NFA terminal vertex
    SvaStateVertex* m_andRhsTermp = nullptr;  // RHS sub-NFA terminal vertex
    AstNodeExpr* m_andLhsCondp = nullptr;  // OWNED; LHS final condition (may be nullptr)
    AstNodeExpr* m_andRhsCondp = nullptr;  // OWNED; RHS final condition (may be nullptr)
    // Reject sink for SAnd rejectOnFail wiring; not a state-signal source
    bool m_isRejectSink = false;
    // In-window vertex of a strong s_always[m:n]: if its state is still set at
    // end-of-simulation the universal-quantifier window never completed, which is
    // a liveness failure (IEEE 1800-2023 16.12.11 strong semantics).
    bool m_strongPending = false;
    // Ring introduced for the checked portion of a bounded strong s_always window.
    bool m_strongAlwaysRing = false;

    // CONSTRUCTORS
    explicit SvaStateVertex(V3Graph* graphp)
        : V3GraphVertex{graphp} {}
    ~SvaStateVertex() override {
        if (m_delayRingClearCondp)
            VL_DO_DANGLING(m_delayRingClearCondp->deleteTree(), m_delayRingClearCondp);
        if (m_delayRingAdvanceCondp)
            VL_DO_DANGLING(m_delayRingAdvanceCondp->deleteTree(), m_delayRingAdvanceCondp);
        if (m_abortClearp) VL_DO_DANGLING(m_abortClearp->deleteTree(), m_abortClearp);
        if (m_abortRejectp) VL_DO_DANGLING(m_abortRejectp->deleteTree(), m_abortRejectp);
        if (m_andLhsCondp) VL_DO_DANGLING(m_andLhsCondp->deleteTree(), m_andLhsCondp);
        if (m_andRhsCondp) VL_DO_DANGLING(m_andRhsCondp->deleteTree(), m_andRhsCondp);
    }
    // METHODS
    // LCOV_EXCL_START -- Graphviz dump only
    string name() const override {
        string name = "s" + cvtToStr(color());
        if (m_delayRingSize) {
            name += "\\n";
            name += m_isFixedDelayRing ? "fixed chain " : "range chain ";
            name += cvtToStr(m_delayRingSize) + " slots";
        }
        return name;
    }
    string dotColor() const override {
        if (m_isMatch) return "red";
        if (m_delayRingSize) return "blue";
        if (m_isAndCombiner) return "purple";
        return "black";
    }
    // LCOV_EXCL_STOP
    // Access per-vertex algorithm data (valid only during lowering phase)
    SvaVertexData* datap() const { return static_cast<SvaVertexData*>(userp()); }
};

// NFA transition edge -- clocked (##1) or combinational link (##0)
class SvaTransEdge final : public V3GraphEdge {
    VL_RTTI_IMPL(SvaTransEdge, V3GraphEdge)
public:
    AstNodeExpr* m_condp;  // Transition condition; nullptr = unconditional; OWNED
    // Temporal guards scoping this edge, owned by SvaGraph. Lowering ANDs into m_condp the
    // ones the source state does not already imply.
    std::vector<AstNodeExpr*> m_guardps;
    bool m_consumesCycle;  // true = clocked edge (##1), false = link (##0/boolean)
    // Reject when source is active and condp is false; set only on
    // outermost required-step Link
    bool m_rejectOnFail = false;
    // Optional dynamic condition vertex for m_rejectOnFail. Used when the
    // success condition is another NFA state rather than a static expression.
    SvaStateVertex* m_condVtxp = nullptr;

    // CONSTRUCTORS
    SvaTransEdge(V3Graph* graphp, V3GraphVertex* fromp, V3GraphVertex* top, AstNodeExpr* condp,
                 bool consumesCycle)
        : V3GraphEdge{graphp, fromp, top, /*weight=*/1}
        , m_condp{condp}
        , m_consumesCycle{consumesCycle} {}
    ~SvaTransEdge() override {
        if (m_condp) VL_DO_DANGLING(m_condp->deleteTree(), m_condp);
    }
    // METHODS
    // AND condp, which may be nullptr, into the transition condition, taking ownership
    void andCond(FileLine* const flp, AstNodeExpr* const condp) {
        if (!condp) return;
        m_condp = m_condp ? new AstLogAnd{flp, m_condp, condp} : condp;
    }
    // LCOV_EXCL_START -- Graphviz dump only
    string dotLabel() const override { return m_consumesCycle ? "##1" : "link"; }
    string dotStyle() const override { return m_consumesCycle ? "" : "dashed"; }
    // LCOV_EXCL_STOP
    // Typed accessors for NFA vertices
    SvaStateVertex* fromVtxp() const { return static_cast<SvaStateVertex*>(fromp()); }
    SvaStateVertex* toVtxp() const { return static_cast<SvaStateVertex*>(top()); }
};

// NFA graph container
class SvaGraph final {
public:
    V3Graph m_graph;  // Owns all vertices and edges
    // A terminal guarded choice can share the eligible starts at a common early
    // endpoint. Only the attempt exactly N clocks old can match the fixed endpoint.
    struct GuardedChoice final {
        AstNodeExpr* propp = nullptr;  // Root eligible for this lowering; borrowed
        AstNodeExpr* guardp = nullptr;  // Optional throughout guard; borrowed
        AstNodeExpr* requiredp = nullptr;  // Gates sampled only when a new attempt starts
        AstNodeExpr* earlyp = nullptr;
        AstNodeExpr* latep = nullptr;
        SvaStateVertex* entryp = nullptr;
        SvaStateVertex* duep = nullptr;
        bool unbounded = false;
    } m_choice;
    SvaStateVertex* m_startVertexp = nullptr;  // Trigger/start vertex
    SvaStateVertex* m_matchVertexp = nullptr;  // Sequence-match terminal vertex
    VNDeleter m_deleter;  // Deletes the temporal guard expressions
    bool m_lowered = false;  // Lowering folded the guards into the edge conditions

    SvaGraph() = default;
    VL_UNCOPYABLE(SvaGraph);
    // Take ownership of a temporal guard
    AstNodeExpr* addGuard(AstNodeExpr* const guardp) {
        m_deleter.pushDeletep(guardp);
        return guardp;
    }

    // Create a new state vertex
    SvaStateVertex* createStateVertex() { return new SvaStateVertex{&m_graph}; }
    // Create the match terminal vertex
    SvaStateVertex* createMatchVertex() {
        SvaStateVertex* const vtxp = createStateVertex();
        vtxp->m_isMatch = true;
        m_matchVertexp = vtxp;
        return vtxp;
    }
    // Add a clocked transition edge (##1)
    SvaTransEdge* addClockedEdge(SvaStateVertex* fromp, SvaStateVertex* top,
                                 AstNodeExpr* condp = nullptr) {
        return new SvaTransEdge{&m_graph, fromp, top, condp, /*consumesCycle=*/true};
    }
    // Add a combinational link (##0 / boolean condition)
    SvaTransEdge* addLink(SvaStateVertex* fromp, SvaStateVertex* top,
                          AstNodeExpr* condp = nullptr) {
        return new SvaTransEdge{&m_graph, fromp, top, condp, /*consumesCycle=*/false};
    }
    // Collect all edges into a flat vector for iteration.
    // Used by the lowering phase which needs global edge scans.
    std::vector<const SvaTransEdge*> allEdges() const {
        std::vector<const SvaTransEdge*> result;
        for (const V3GraphVertex& vtxr : m_graph.vertices()) {
            for (const V3GraphEdge& edger : vtxr.outEdges()) {
                result.push_back(static_cast<const SvaTransEdge*>(&edger));
            }
        }
        return result;
    }
};

//######################################################################
// Builder result: terminal vertex + optional final condition (match Link condition).
struct BuildResult final {
    SvaStateVertex* termVertexp;  // Primary terminal; contributes to both match and reject
    AstNodeExpr* finalCondp;  // nullptr = unconditional
    // Mid-window sources for range delays (pure boolean RHS): match-only (isUnbounded)
    std::vector<SvaStateVertex*> midSources;
    bool errorEmitted = false;  // Builder already emitted specific error; skip generic
    // For cover_sequence: when true, midSources already enumerate every
    // end-of-match, so wireMatchAndMidSources must NOT add the main
    // termVtxp -> matchVertex Link (would double-count via the merge vertex).
    bool termIsMidMerge = false;
    bool valid() const { return termVertexp != nullptr; }
    static BuildResult fail(bool errored = false) { return {nullptr, nullptr, {}, errored}; }
    static BuildResult failWithError() { return {nullptr, nullptr, {}, true}; }
};

// Parser-marked SAnd of overlapped implications: a property if/else/case.
static bool hasPropertyControlConjunction(const AstNodeExpr* nodep) {
    return nodep->exists([](const AstSAnd* andp) { return andp->propertyControl(); });
}

static AstConst* newTypedConstp(FileLine* const flp, const AstNodeDType* const dtypep,
                                const uint32_t value) {
    AstConst* const constp = new AstConst{flp, AstConst::DTyped{}, dtypep};
    constp->num().setLong(value);
    return constp;
}

static AstNodeExpr* sampled(AstNodeExpr* exprp) {
    return new AstSampled{exprp->fileline(), exprp, exprp->dtypep(), true};
}

// $sampled clone of condp, nullptr if condp is nullptr
static AstNodeExpr* sampledClone(AstNodeExpr* condp) {
    return condp ? sampled(condp->cloneTreePure(false)) : nullptr;
}

// AND of $sampled clones of condps[startIdx..], nullptr if there are none
static AstNodeExpr* sampledConjunction(FileLine* flp, const std::vector<AstNodeExpr*>& condps,
                                       size_t startIdx = 0) {
    AstNodeExpr* resultp = nullptr;
    for (size_t i = startIdx; i < condps.size(); ++i) {
        AstNodeExpr* const sp = sampledClone(condps[i]);
        resultp = resultp ? new AstLogAnd{flp, resultp, sp} : sp;
    }
    return resultp;
}

static AstNodeExpr* assertKillGet(FileLine* flp, VAssertType type,
                                  VAssertDirectiveType directiveType) {
    return new AstCExpr{flp, AstCExpr::Pure{},
                        V3AssertCommon::assertCtlGetCall("ASSERT_CTL_KILL", type, directiveType),
                        32};
}

static AstIf* newPassOnIf(FileLine* flp, AstNodeExpr* firep, AstNodeStmt* bodyp,
                          AstNodeCoverOrAssert* assertp, bool vacuous) {
    AstNodeExpr* const enabledp = V3AssertCommon::actionOnCond(
        assertp, vacuous ? VAssertAction::VACUOUS : VAssertAction::NONVACUOUS);
    AstIf* const ifp = new AstIf{flp, new AstLogAnd{flp, firep, enabledp}, bodyp};
    ifp->isBoundsCheck(true);
    ifp->user1(true);
    return ifp;
}

static AstAlways* newAssertAlways(FileLine* flp, VAlwaysKwd kwd, AstSenTree* sentreep,
                                  AstNodeStmt* bodyp) {
    AstAlways* const alwaysp = new AstAlways{flp, kwd, sentreep, bodyp};
    alwaysp->foreach([](AstNodeVarRef* nodep) {
        nodep->fileline()->modifyWarnOff(V3ErrorCode::SYNCASYNCNET, true);
    });
    return alwaysp;
}

//######################################################################
// NFA Builder

class SvaNfaBuilder final {
    SvaGraph& m_graph;  // NFA graph being built
    AstNodeModule* const m_modp;  // Module to receive hoisted sampled-prop temps
    AstSenTree* const m_clockp;  // Clock for generated NFA history
    VNDeleter m_choicePredicates;  // Synthetic predicates borrowed by the terminal choice
    V3UniqueNames& m_propTempNames;  // Module-shared temp-var name source
    std::vector<AstNodeExpr*> m_temporalGuardStack;  // Guards active across nested temporal states
    // Outer abort conditions, AND-ed as !cond into inner abort edges
    // (IEEE 1800-2023 16.12.14 outer-wraps-inner).
    std::vector<AstNodeExpr*> m_outerAbortStack;
    bool m_inUnboundedScope = false;  // Sticky: nodes created after inherit liveness
    bool m_markStrongPending = false;  // Mark new vertices as strong s_always in-window
    // A cover only records matches, so a pending obligation at $finish is not a failure
    bool m_noEosFailure = false;
    // IEEE 1800-2023 16.14.3 cover sequence: each end-of-match fires the action,
    // not just the first. Builder builds parallel-branch (no first-match-wins)
    // topology when true. Default false preserves cover_property semantics.
    bool m_isCoverSeq = false;
    // Unsupported endpoint topology must reject, not ignore, or the wait hangs
    bool m_isSeqEvent = false;
    bool m_retiringRange = false;  // Terminal range clears successful attempts
    bool m_inSequencePrefix = false;  // Prefix composition does not preserve every endpoint
    // Building a body leaf, where a boolean disjunction must be able to reject (see buildOrMerge)
    bool m_wantBoolLeaf = false;

    struct RangeDelayRejectInfo final {
        SvaStateVertex* startp = nullptr;
        unsigned range = 0;
        int rhsLen = 0;
    };

    void warnEndpointUnsupported(FileLine* flp, const string& what) const {
        if (m_isSeqEvent) {
            flp->v3warn(E_UNSUPPORTED,
                        "Unsupported: sequence used as an event control with " << what);
        } else {
            flp->v3warn(COVERIGN, "Ignoring unsupported: cover sequence with " << what);
        }
    }

    // Scope an edge by all active temporal guards (supports nesting)
    SvaTransEdge* scopeEdge(SvaTransEdge* const edgep) {
        edgep->m_guardps = m_temporalGuardStack;
        return edgep;
    }

    static unsigned getConstUInt(AstNodeExpr* exprp) {
        AstNodeExpr* const constp = V3Const::constifyEdit(exprp->cloneTreePure(false));
        const AstConst* const cp = VN_CAST(constp, Const);
        const unsigned val = cp ? cp->toUInt() : 0;
        VL_DO_DANGLING(constp->deleteTree(), constp);
        return val;
    }

    // Static fixed-length analysis: clock ticks from entry to terminal, or -1.
    // Used by SIntersect to verify IEEE 1800-2023 16.9.6 equal-length precondition.
    //
    // Supported:
    //  - Boolean leaf (default)              -> 0
    //  - AstSExpr with fixed cycle delay     -> pre + N + body
    //  - AstSExpr with range delay M==N      -> pre + N + body
    //  - AstSThroughout                      -> length of rhsp (the seq)
    // Unsupported (returns -1):
    //  - Range delays with M != N            -> variable
    //  - Unbounded waits ##[M:$]             -> infinite/variable
    //  - ConsRep / SGotoRep / SAnd / SOr     -> defer (rare in intersect)
    //  - SIntersect nested in SIntersect     -> defer
    static int fixedLength(AstNodeExpr* nodep) {
        if (AstSExpr* const sexprp = VN_CAST(nodep, SExpr)) {
            AstDelay* const delayp = VN_CAST(sexprp->delayp(), Delay);
            if (!delayp || !delayp->isCycleDelay()) return -1;
            unsigned delayCycles;
            if (delayp->isRangeDelay()) {
                if (delayp->isUnbounded()) return -1;  // LCOV_EXCL_LINE
                const unsigned minD = getConstUInt(delayp->lhsp());
                const unsigned maxD = getConstUInt(delayp->rhsp());
                if (minD != maxD) return -1;
                delayCycles = minD;
            } else {
                delayCycles = getConstUInt(delayp->lhsp());
            }
            int preLen = 0;
            if (AstNodeExpr* const prep = sexprp->preExprp()) {
                preLen = fixedLength(prep);
                if (preLen < 0) return -1;  // LCOV_EXCL_LINE
            }
            const int bodyLen = fixedLength(sexprp->exprp());
            if (bodyLen < 0) return -1;  // LCOV_EXCL_LINE
            return preLen + delayCycles + bodyLen;
        }
        if (AstSThroughout* const throughp = VN_CAST(nodep, SThroughout)) {
            return fixedLength(throughp->rhsp());
        }
        if (AstSOr* const orp = VN_CAST(nodep, SOr)) {
            // Alternatives must share one end cycle; buildSWithin relies on
            // this to pair the OR with an SIntersect.
            const int lhsLen = fixedLength(orp->lhsp());
            const int rhsLen = fixedLength(orp->rhsp());
            if (lhsLen < 0 || rhsLen < 0 || lhsLen != rhsLen) return -1;
            return lhsLen;
        }
        if (AstSWithin* const withinp = VN_CAST(nodep, SWithin)) {
            // `seq1 within seq2` ends at seq2's end cycle (IEEE 16.9.10).
            const int lhsLen = fixedLength(withinp->lhsp());
            const int rhsLen = fixedLength(withinp->rhsp());
            if (lhsLen < 0 || rhsLen < 0 || lhsLen > rhsLen) return -1;
            return rhsLen;
        }
        // LCOV_EXCL_START -- defensive: V3AssertPre rejects composite SVA ops
        // nested in an intersect arm before fixedLength runs (clock-context
        // resolution fails). Kept as a guard in case future parser relaxations
        // permit it.
        if (nodep->isMultiCycleSva()) return -1;
        // LCOV_EXCL_STOP
        // Plain boolean expression (no SVA constructs) -- 0 cycles.
        return 0;
    }

    // Contiguous match-length range [lo,hi] for an operand whose length varies
    // from AT MOST ONE ranged cycle delay; {-1,-1} otherwise. Drives the
    // variable-length `intersect` lowering (IEEE 1800-2023 16.9.6): more than
    // one ranged delay would make the per-length realization ambiguous, so it
    // is reported unsupported rather than mis-paired.
    static std::pair<int, int> lengthRange(AstNodeExpr* nodep) {
        if (AstSExpr* const sexprp = VN_CAST(nodep, SExpr)) {
            AstDelay* const delayp = VN_CAST(sexprp->delayp(), Delay);
            if (!delayp || !delayp->isCycleDelay()) return {-1, -1};
            std::pair<int, int> delayRange;
            if (delayp->isRangeDelay()) {
                if (delayp->isUnbounded()) return {-1, -1};
                const unsigned minD = getConstUInt(delayp->lhsp());
                const unsigned maxD = getConstUInt(delayp->rhsp());
                delayRange = {minD, maxD};
            } else {
                const unsigned d = getConstUInt(delayp->lhsp());
                delayRange = {d, d};
            }
            std::pair<int, int> preRange{0, 0};
            if (AstNodeExpr* const prep = sexprp->preExprp()) {
                preRange = lengthRange(prep);
                if (preRange.first < 0) return {-1, -1};
            }
            const std::pair<int, int> bodyRange = lengthRange(sexprp->exprp());
            if (bodyRange.first < 0) return {-1, -1};
            const int variableParts = (preRange.first != preRange.second)
                                      + (delayRange.first != delayRange.second)
                                      + (bodyRange.first != bodyRange.second);
            if (variableParts > 1) return {-1, -1};
            return {preRange.first + delayRange.first + bodyRange.first,
                    preRange.second + delayRange.second + bodyRange.second};
        }
        if (AstSThroughout* const throughp = VN_CAST(nodep, SThroughout)) {
            return lengthRange(throughp->rhsp());
        }
        if (nodep->isMultiCycleSva()) return {-1, -1};
        return {0, 0};  // plain boolean -- 0 cycles
    }

    // Clone `operand` with its sole variable ranged cycle delay pinned so the
    // total match length is exactly `len`. `lo` is the operand's minimum length
    // (lengthRange().first). A fixed operand has no such delay and is returned
    // as a plain clone (callers only request its single achievable length).
    static AstNodeExpr* realizeAtLength(AstNodeExpr* operandp, int len, int lo) {
        AstNodeExpr* const clonep = operandp->cloneTreePure(false);
        AstDelay* rangeDelayp = nullptr;
        clonep->foreach([&](AstDelay* dp) {
            if (!rangeDelayp && dp->isRangeDelay() && !dp->isUnbounded()
                && getConstUInt(dp->lhsp()) != getConstUInt(dp->rhsp())) {
                rangeDelayp = dp;
            }
        });
        if (rangeDelayp) {
            FileLine* const flp = rangeDelayp->fileline();
            const unsigned pinned = getConstUInt(rangeDelayp->lhsp()) + (len - lo);
            AstNodeExpr* const oldMinp = rangeDelayp->lhsp();
            oldMinp->replaceWith(new AstConst{flp, pinned});
            VL_DO_DANGLING(oldMinp->deleteTree(), oldMinp);
            // Drop the max bound so it lowers as a fixed `##d`, not `##[d:d]`.
            AstNode* const oldMaxp = rangeDelayp->rhsp()->unlinkFrBack();
            VL_DO_DANGLING(oldMaxp->deleteTree(), oldMaxp);
        }
        return clonep;
    }

    // Cuts AST size from O(N * sizeof(exprp)) to O(N) + O(sizeof(exprp)) by
    // sharing a single `VarRef` across N check edges. Hoist also matches the
    // IEEE 1800-2023 16.9.9 "single preponed-region snapshot" semantic for
    // any exprp -- even an impure one would now evaluate exactly once per
    // clock instead of N times. Orphan temps from failed builds are unused
    // MODULETEMPs and are removed by V3Dead.
    AstVar* tryHoistSampled(AstNodeExpr* exprp, FileLine* flp, unsigned cloneCount) {
        constexpr unsigned kHoistThreshold = 2;
        if (cloneCount < kHoistThreshold) return nullptr;
        AstVar* const tempVarp
            = new AstVar{flp, VVarType::MODULETEMP, m_propTempNames.get(exprp), exprp->dtypep()};
        tempVarp->lifetime(VLifetime::STATIC_EXPLICIT);
        m_modp->addStmtsp(tempVarp);
        AstAssign* const assignp = new AstAssign{flp, new AstVarRef{flp, tempVarp, VAccess::WRITE},
                                                 sampledClone(exprp)};
        m_modp->addStmtsp(newAssertAlways(flp, VAlwaysKwd::ALWAYS_COMB, nullptr, assignp));
        return tempVarp;
    }

    static AstNodeExpr* sampledRefOrClone(AstVar* hoistVarp, AstNodeExpr* exprp, FileLine* flp) {
        if (hoistVarp) return new AstVarRef{flp, hoistVarp, VAccess::READ};
        return sampledClone(exprp);
    }

    // Create vertex and inherit temporal guards from the current scope.
    SvaStateVertex* scopedCreateVertex() {
        SvaStateVertex* const vtxp = m_graph.createStateVertex();
        vtxp->m_guardps = m_temporalGuardStack;
        if (m_inUnboundedScope) vtxp->m_isUnbounded = true;
        if (m_markStrongPending) vtxp->m_strongPending = true;
        return vtxp;
    }

    // Scope every edge/link by the current temporal guards.
    SvaTransEdge* guardedLink(SvaStateVertex* fromp, SvaStateVertex* top,
                              AstNodeExpr* condp = nullptr) {
        return scopeEdge(m_graph.addLink(fromp, top, condp));
    }
    SvaTransEdge* guardedEdge(SvaStateVertex* fromp, SvaStateVertex* top,
                              AstNodeExpr* condp = nullptr) {
        return scopeEdge(m_graph.addClockedEdge(fromp, top, condp));
    }

    SvaStateVertex* addDelayChain(SvaStateVertex* startp, unsigned size, bool isFixed = true,
                                  AstNodeExpr* clearCondp = nullptr,
                                  AstNodeExpr* advanceCondp = nullptr) {
        if (isFixed && size == 0) return startp;
        UASSERT_OBJ(size > 0, startp, "Delay chain needs at least one slot");
        if (isFixed && size == 1 && !advanceCondp) {
            SvaStateVertex* const nextp = scopedCreateVertex();
            guardedEdge(startp, nextp);
            return nextp;
        }
        SvaStateVertex* const ringVtxp = scopedCreateVertex();
        ringVtxp->m_isFixedDelayRing = isFixed;
        ringVtxp->m_delayRingSize = size;
        if (clearCondp) {
            UASSERT_OBJ(!isFixed, startp, "Fixed delay cannot have a clear condition");
            ringVtxp->m_delayRingClearCondp = clearCondp->cloneTreePure(false);
        }
        ringVtxp->m_delayRingAdvanceCondp = advanceCondp;
        if (isFixed) {
            guardedEdge(startp, ringVtxp);
        } else {
            guardedLink(startp, ringVtxp);
        }
        return ringVtxp;
    }

    // Build NFA for an SExpr. finalCond = RHS (not yet added as a vertex).
    // isTopLevelStep: marks outermost required boolean check as rejectOnFail.
    // Apply a range delay `##[M:N]` to currentp. Returns true on success. On
    // failure, emits a diagnostic and returns false.
    bool applyRangeDelay(AstSExpr* sexprp, SvaStateVertex*& currentp,
                         std::vector<SvaStateVertex*>& midSources, bool lastStep,
                         RangeDelayRejectInfo* rangeRejectInfop = nullptr) {
        FileLine* const flp = sexprp->fileline();
        AstDelay* const delayp = VN_AS(sexprp->delayp(), Delay);
        AstNodeExpr* const rhsExprp = sexprp->exprp();
        const unsigned minDelay = getConstUInt(delayp->lhsp());
        if (delayp->isUnbounded()) {
            // `##[M:$]`: wait M cycles, then retain every matured attempt in a
            // one-slot ring while also exposing the first eligible tick.
            currentp = addDelayChain(currentp, minDelay);
            const bool retireOnMatch
                = lastStep && !m_isCoverSeq && !m_inSequencePrefix && !rhsExprp->isMultiCycleSva();
            if (retireOnMatch) m_retiringRange = true;
            SvaStateVertex* const waitRingp
                = addDelayChain(currentp, 1, false, retireOnMatch ? rhsExprp : nullptr);
            // The ring's live count is updated in NBA, so this link retains the previous
            // tick's live attempts alongside new arrivals for the next tick.
            guardedLink(waitRingp, waitRingp);
            SvaStateVertex* const mergeVtxp = scopedCreateVertex();
            guardedLink(currentp, mergeVtxp);
            guardedLink(waitRingp, mergeVtxp);
            currentp = mergeVtxp;
            currentp->m_isUnbounded = true;  // Liveness, so no reject.
            m_inUnboundedScope = true;
            return true;
        }
        const unsigned maxDelay = getConstUInt(delayp->rhsp());
        if (minDelay == maxDelay) {
            currentp = addDelayChain(currentp, minDelay);
            return true;
        }
        const unsigned range = maxDelay - minDelay;
        currentp = addDelayChain(currentp, minDelay);
        const bool multiCycleRhs = rhsExprp->isMultiCycleSva();
        const AstNodeExpr* const preExprp = sexprp->preExprp();
        // Prefix and nested-sequence composition can lose endpoints or their multiplicity
        // required by cover sequence (IEEE 1800-2023 16.14.3), regardless of the range width.
        if (m_isCoverSeq
            && (multiCycleRhs || m_inSequencePrefix
                || (preExprp && preExprp->isMultiCycleSva()))) {
            warnEndpointUnsupported(flp, "this ranged cycle delay");
            return false;
        }
        if (m_inSequencePrefix) {
            flp->v3warn(E_UNSUPPORTED,
                        "Unsupported: Bounded ranged cycle delay in a sequence prefix");
            return false;
        }
        if (multiCycleRhs) {
            // Launch a candidate at every eligible tick. Candidate-local misses are not
            // assertion rejects while a later position can still match.
            if (rangeRejectInfop) {
                const int rhsLen = fixedLength(rhsExprp);
                if (rhsLen >= 0) *rangeRejectInfop = {currentp, range, rhsLen};
            }
            SvaStateVertex* const tailp = addDelayChain(currentp, range + 1U, false);
            SvaStateVertex* const mergeVtxp = scopedCreateVertex();
            mergeVtxp->m_isUnbounded = true;
            guardedLink(currentp, mergeVtxp);
            guardedLink(tailp, mergeVtxp);
            currentp = mergeVtxp;
            m_inUnboundedScope = true;
        } else {
            // The first eligible tick is explicit. The ring retains attempts for the
            // remaining ticks and exposes the final tick for rejection. Only properties
            // clear on success, since cover sequence counts every endpoint.
            if (lastStep && !m_isCoverSeq) m_retiringRange = true;
            midSources.push_back(currentp);
            currentp
                = addDelayChain(currentp, range + 1U, false, m_isCoverSeq ? nullptr : rhsExprp);
        }
        return true;
    }

    void addFiniteRangeReject(const RangeDelayRejectInfo& info, const BuildResult& result) {
        if (!info.startp) return;

        SvaStateVertex* const expiryVtxp = addDelayChain(info.startp, info.range + info.rhsLen);
        SvaStateVertex* const expiryMatchp = scopedCreateVertex();
        std::vector<SvaStateVertex*> sources = result.midSources;
        sources.push_back(result.termVertexp);
        for (SvaStateVertex* const srcp : sources) {
            SvaStateVertex* const successNowp = scopedCreateVertex();
            guardedLink(srcp, successNowp, sampledClone(result.finalCondp));
            // Retain a success through the latest deadline it can satisfy.
            SvaStateVertex* const historyp = addDelayChain(successNowp, info.range + 1U, false);
            guardedLink(successNowp, expiryMatchp);
            guardedLink(historyp, expiryMatchp);
        }

        SvaStateVertex* const sinkVtxp = m_graph.createStateVertex();
        sinkVtxp->m_isRejectSink = true;
        SvaTransEdge* const rejectp = m_graph.addLink(expiryVtxp, sinkVtxp);
        rejectp->m_rejectOnFail = true;
        rejectp->m_condVtxp = expiryMatchp;
    }

    BuildResult buildSExpr(AstSExpr* sexprp, SvaStateVertex* entryVtxp, bool isTopLevelStep,
                           bool wantBoolLeaf) {
        VL_RESTORER(m_wantBoolLeaf);
        AstDelay* const delayp = VN_CAST(sexprp->delayp(), Delay);
        if (!delayp || !delayp->isCycleDelay()) return BuildResult::fail();

        AstNodeExpr* const exprp = sexprp->exprp();

        // Decide a fixed-length suffix at its end, when this attempt is old enough.
        if (delayp->isRangeDelay() && isTopLevelStep && !m_isCoverSeq && !m_inSequencePrefix) {
            if (AstSExpr* const endp = rangedFixedEndp(sexprp)) {
                return buildFromLoweringTree(endp, entryVtxp, isTopLevelStep);
            }
        }

        // Handle LHS (preExpr)
        SvaStateVertex* currentp = entryVtxp;
        if (AstNodeExpr* const preExprp = sexprp->preExprp()) {
            VL_RESTORER(m_inSequencePrefix);
            m_inSequencePrefix = true;
            m_wantBoolLeaf = wantBoolLeaf;  // E.g. (q || c) ##1 p
            const BuildResult pre = buildExpr(preExprp, currentp, isTopLevelStep);
            if (!pre.valid()) return BuildResult::fail(pre.errorEmitted);  // LCOV_EXCL_LINE
            if (pre.finalCondp) {
                SvaStateVertex* const condVtxp = scopedCreateVertex();
                SvaTransEdge* const edgep
                    = guardedLink(pre.termVertexp, condVtxp, sampledClone(pre.finalCondp));
                if (isTopLevelStep && !pre.termVertexp->m_isUnbounded && !m_inUnboundedScope) {
                    // Do not mark liveness sources: first boolean check is deferred.
                    edgep->m_rejectOnFail = true;
                }
                freeUnlinkedCondp(pre.finalCondp);
                currentp = condVtxp;
            } else {
                currentp = pre.termVertexp;
            }
        }

        // Handle delay
        std::vector<SvaStateVertex*> rangeMidSources;
        RangeDelayRejectInfo rangeRejectInfo;
        const bool addRangeReject = isTopLevelStep && !m_inUnboundedScope;
        if (delayp->isRangeDelay()) {
            if (!applyRangeDelay(sexprp, currentp, rangeMidSources, isTopLevelStep,
                                 addRangeReject ? &rangeRejectInfo : nullptr)) {
                return BuildResult::failWithError();
            }
        } else {
            const unsigned delayCycles = getConstUInt(delayp->lhsp());
            currentp = addDelayChain(currentp, delayCycles);
        }

        // Multi-cycle RHS: recurse (only plain boolean is returned as finalCondp).
        if (exprp->isMultiCycleSva()) {
            // After the delay, only a concatenation is a body leaf, e.g. x ##1 (q || c) ##1 p.
            // A sequence 'or' there still needs the merge vertex
            m_wantBoolLeaf = wantBoolLeaf && VN_IS(exprp, SExpr);
            const BuildResult result = buildExpr(exprp, currentp, isTopLevelStep);
            if (result.valid()) addFiniteRangeReject(rangeRejectInfo, result);
            return result;
        }
        return {currentp, exprp, std::move(rangeMidSources)};
    }

    BuildResult buildConsRep(AstSConsRep* repp, SvaStateVertex* entryVtxp,
                             bool isTopLevelStep = false) {
        FileLine* const flp = repp->fileline();
        AstNodeExpr* const exprp = repp->exprp();
        // Multi-cycle expr in ConsRep not yet supported; bail to avoid invalid AST.
        if (exprp->isMultiCycleSva()) {
            repp->v3warn(E_UNSUPPORTED, "Unsupported: multi-cycle sequence expression inside"
                                        " consecutive repetition (IEEE 1800-2023 16.9.2)");
            return BuildResult::failWithError();
        }
        const unsigned minN = getConstUInt(repp->countp());

        // Sum sites across prefix + unbounded/range tail so one hoist covers
        // every check edge of this repetition.
        unsigned totalSites = minN;
        if (repp->unbounded()) {
            totalSites += 1;
        } else if (repp->maxCountp()) {
            totalSites += getConstUInt(repp->maxCountp()) - minN;
        }
        AstVar* const hoistVarp = tryHoistSampled(exprp, flp, totalSites);

        // Cover-sequence (IEEE 1800-2023 16.14.3): collect each end-of-match
        // position so they all fire the action, not just the merged terminal.
        std::vector<SvaStateVertex*> consMidSources;

        SvaStateVertex* currentp = entryVtxp;
        for (unsigned i = 0; i < minN; ++i) {
            // Keep the first repetition explicit, collapse all remaining checks into the ring.
            if (i == 1) {
                currentp = addDelayChain(currentp, minN - 1);
                currentp->m_delayRingClearCondp
                    = new AstLogNot{flp, sampledRefOrClone(hoistVarp, exprp, flp)};
                currentp->m_replayAbortReject = true;
                if (isTopLevelStep) {
                    currentp->m_guardps.push_back(
                        m_graph.addGuard(sampledRefOrClone(hoistVarp, exprp, flp)));
                }
                i = minN - 1;
            }
            // Every repetition in the minimum prefix is required.
            SvaStateVertex* const condVtxp = scopedCreateVertex();
            SvaTransEdge* const linkp
                = guardedLink(currentp, condVtxp, sampledRefOrClone(hoistVarp, exprp, flp));
            // Only an outermost required step rejects the property. Its first check is explicit,
            // later required checks reject through the ring's throughout guard.
            if (isTopLevelStep && i == 0) linkp->m_rejectOnFail = true;
            currentp = condVtxp;
        }
        // After minN: currentp is the first valid end-of-match position for [*m:n].
        if (m_isCoverSeq && (repp->unbounded() || repp->maxCountp())) {
            consMidSources.push_back(currentp);
        }

        if (repp->unbounded()) {
            if (minN == 0) {
                SvaStateVertex* const waitVtxp = scopedCreateVertex();
                guardedEdge(currentp, waitVtxp);
                SvaStateVertex* const checkVtxp = scopedCreateVertex();
                guardedLink(waitVtxp, checkVtxp, sampledRefOrClone(hoistVarp, exprp, flp));
                guardedEdge(checkVtxp, waitVtxp);
                guardedLink(currentp, checkVtxp);
                currentp = checkVtxp;
            } else {
                SvaStateVertex* const loopBackVtxp = scopedCreateVertex();
                guardedEdge(currentp, loopBackVtxp);
                SvaStateVertex* const reCheckVtxp = scopedCreateVertex();
                guardedLink(loopBackVtxp, reCheckVtxp, sampledRefOrClone(hoistVarp, exprp, flp));
                guardedEdge(reCheckVtxp, loopBackVtxp);
                guardedLink(reCheckVtxp, currentp);
            }
            currentp->m_isUnbounded = true;
            m_inUnboundedScope = true;
        } else if (repp->maxCountp()) {
            const unsigned maxN = getConstUInt(repp->maxCountp());
            SvaStateVertex* const mergeVtxp = scopedCreateVertex();
            guardedLink(currentp, mergeVtxp);
            unsigned tailMinN = minN;
            SvaStateVertex* tailStartp = currentp;
            if (minN == 0) {
                // Build the first optional iteration explicitly. Feeding the empty endpoint
                // directly into a range ring would incorrectly keep that match alive.
                SvaStateVertex* const nextVtxp = scopedCreateVertex();
                guardedEdge(currentp, nextVtxp);
                SvaStateVertex* const checkVtxp = scopedCreateVertex();
                guardedLink(nextVtxp, checkVtxp, sampledRefOrClone(hoistVarp, exprp, flp));
                guardedLink(checkVtxp, mergeVtxp);
                if (m_isCoverSeq) consMidSources.push_back(checkVtxp);
                tailStartp = checkVtxp;
                tailMinN = 1;
            }
            if (maxN > tailMinN) {
                // Add tail-ring only if the tail is non-empty.
                SvaStateVertex* const nextVtxp
                    = addDelayChain(tailStartp, maxN - tailMinN + 1, false);
                nextVtxp->m_delayRingClearCondp
                    = new AstLogNot{flp, sampledRefOrClone(hoistVarp, exprp, flp)};
                nextVtxp->m_replayAbortReject = true;
                SvaStateVertex* const checkVtxp = scopedCreateVertex();
                guardedLink(nextVtxp, checkVtxp, sampledRefOrClone(hoistVarp, exprp, flp));
                guardedLink(checkVtxp, mergeVtxp);
                if (m_isCoverSeq) consMidSources.push_back(checkVtxp);
            }
            currentp = mergeVtxp;
        }
        // finalCond = nullptr (already checked via Links)
        BuildResult res;
        res.termVertexp = currentp;
        res.finalCondp = nullptr;
        res.midSources = std::move(consMidSources);
        // mergeVtxp is the OR of all the end-positions we already pushed to
        // midSources, so the main termVtxp -> matchVertex Link would duplicate.
        res.termIsMidMerge = m_isCoverSeq && !res.midSources.empty();
        return res;
    }

    // always[lo:hi] / s_always[lo:hi] (IEEE 1800-2023 16.12.11).
    BuildResult buildPropAlways(AstPropAlways* nodep, SvaStateVertex* entryVtxp,
                                bool isTopLevelStep = false) {
        AstNodeExpr* const propp = nodep->propp();
        const unsigned lo = getConstUInt(nodep->loBoundp());
        if (VN_IS(nodep->hiBoundp(), Unbounded)) {
            // Weak always [lo:$]: unbounded upper bound (IEEE 1800-2023 16.12.11).
            // p must hold at every clock tick at least lo cycles after the attempt
            // start; those ticks are not required to exist, so there is no
            // end-of-trace obligation (weak). The self-loop keeps the attempt live
            // every cycle; each observed cycle is a safety obligation, so a false p
            // rejects immediately.
            UASSERT_OBJ(!nodep->isStrong(), nodep, "Unbounded always must be weak (V3Width)");
            SvaStateVertex* const livep = addDelayChain(entryVtxp, lo);
            livep->m_isUnbounded = true;
            guardedEdge(livep, livep);  // stay active every subsequent cycle
            SvaStateVertex* const sinkp = m_graph.createStateVertex();
            sinkp->m_isRejectSink = true;
            SvaTransEdge* const rejEdgep = guardedLink(livep, sinkp, sampledClone(propp));
            if (isTopLevelStep) rejEdgep->m_rejectOnFail = true;
            return {livep, nullptr, {}};
        }
        const unsigned hi = getConstUInt(nodep->hiBoundp());
        // Strong s_always[m:n]: mark every in-window registered vertex so an
        // attempt still mid-window at end-of-simulation is reported as a liveness
        // failure (IEEE strong: the n+1 ticks must exist). An attempt that has
        // completed earlier in the trace has already cleared its state, so it is
        // not flagged; an attempt whose final tick coincides with $finish is still
        // flagged, matching the strong reference. Weak always[m:n] is not marked.
        VL_RESTORER(m_markStrongPending);
        m_markStrongPending = nodep->isStrong() && !m_noEosFailure;
        // Check the first in-window tick, then reuse a guarded fixed-delay ring
        // for the remaining ticks instead of creating one state per cycle.
        SvaStateVertex* currentp = addDelayChain(entryVtxp, lo);
        SvaStateVertex* const checkp = scopedCreateVertex();
        SvaTransEdge* const linkp = guardedLink(currentp, checkp, sampledClone(propp));
        if (isTopLevelStep) linkp->m_rejectOnFail = true;
        currentp = checkp;
        m_temporalGuardStack.push_back(m_graph.addGuard(propp->cloneTreePure(false)));
        currentp = addDelayChain(currentp, hi - lo);
        if (nodep->isStrong() && currentp->m_delayRingSize) currentp->m_strongAlwaysRing = true;
        m_temporalGuardStack.pop_back();
        return {currentp, propp, {}};
    }

    BuildResult buildGotoRep(AstSGotoRep* repp, SvaStateVertex* entryVtxp) {
        FileLine* const flp = repp->fileline();
        AstNodeExpr* const exprp = repp->exprp();
        const unsigned minN = getConstUInt(repp->countp());
        if (minN == 0) return BuildResult::fail();
        const bool hasMax = repp->maxCountp() != nullptr;
        const unsigned maxN = hasMax ? getConstUInt(repp->maxCountp()) : minN;
        if (m_isCoverSeq) {
            // Several attempts may coalesce in the one-bit wait vertex before reaching the ring,
            // so a cover sequence action block could run too few times.
            warnEndpointUnsupported(flp, "a goto repetition");
            return BuildResult::failWithError();
        }

        AstVar* const hoistVarp = tryHoistSampled(exprp, flp, 2);

        // A single occurrence can match on entry. Test that sample just like a
        // retry, and only advance to the next tick when the sample is false.
        SvaStateVertex* const waitVtxp = scopedCreateVertex();
        SvaStateVertex* currentp = scopedCreateVertex();
        const auto addTest = [&](SvaStateVertex* fromp) {
            guardedEdge(fromp, waitVtxp,
                        new AstLogNot{flp, sampledRefOrClone(hoistVarp, exprp, flp)});
            guardedLink(fromp, currentp, sampledRefOrClone(hoistVarp, exprp, flp));
        };
        if (maxN == 1) {
            addTest(entryVtxp);
        } else {
            // Preserve the clocked entry used by counted repetition rings.
            guardedEdge(entryVtxp, waitVtxp);
        }
        addTest(waitVtxp);

        if (minN > 1) {
            SvaStateVertex* const ringVtxp = addDelayChain(
                currentp, minN - 1, true, nullptr, sampledRefOrClone(hoistVarp, exprp, flp));
            ringVtxp->m_replayAbortReject = true;
            SvaStateVertex* const checkVtxp = scopedCreateVertex();
            guardedLink(ringVtxp, checkVtxp, sampledRefOrClone(hoistVarp, exprp, flp));
            currentp = checkVtxp;
        }
        if (!hasMax) {
            currentp->m_isUnbounded = true;  // [->N] waits unboundedly
            m_inUnboundedScope = true;
            return {currentp, nullptr, {}};
        }

        // [->M:N]: the range ring holds matches from M through N and advances
        // only on expr, preserving arbitrarily long gaps between occurrences.
        SvaStateVertex* const mergeVtxp = scopedCreateVertex();
        guardedLink(currentp, mergeVtxp);  // accept at match_M
        if (maxN > minN) {
            SvaStateVertex* const ringVtxp
                = addDelayChain(currentp, maxN - minN + 1, false, nullptr,
                                sampledRefOrClone(hoistVarp, exprp, flp));
            ringVtxp->m_replayAbortReject = true;
            SvaStateVertex* const checkVtxp = scopedCreateVertex();
            guardedLink(ringVtxp, checkVtxp, sampledRefOrClone(hoistVarp, exprp, flp));
            guardedLink(checkVtxp, mergeVtxp);
        }
        mergeVtxp->m_isUnbounded = true;  // [->M:N] still has unbounded waits between matches
        m_inUnboundedScope = true;
        return {mergeVtxp, nullptr, {}};
    }

    // True if the sequence has a zero-minimum consecutive repetition, which may match empty
    static bool hasZeroMinRep(const AstNodeExpr* seqp) {
        return seqp->exists(
            [](const AstSConsRep* repp) { return getConstUInt(repp->countp()) == 0; });
    }

    // True if a leaf's condition has no implication or multi-cycle sequence in it
    // (a leaf can be e.g. 'not (x |-> y)')
    static bool isPlainBoolean(const AstNodeExpr* condp) {
        return !condp->exists(
            [](const AstNodeExpr* np) { return np->isMultiCycleSva() || VN_IS(np, Implication); });
    }

    static bool isBooleanSequenceOp(const AstNodeExpr* nodep) {
        return VN_IS(nodep, SAnd) || VN_IS(nodep, SOr) || VN_IS(nodep, SThroughout);
    }

    // A one-tick sequence can be sampled as a single predicate when its consumer
    // tracks starts explicitly. Match-item assignments must remain on their endpoint.
    static bool isBooleanSequence(const AstNodeExpr* nodep) {
        if (isBooleanSequenceOp(nodep)) {
            const AstNodeBiop* const opp = VN_AS(nodep, NodeBiop);
            return isBooleanSequence(opp->lhsp()) && isBooleanSequence(opp->rhsp());
        }
        return !nodep->exists([](const AstNodeExpr* childp) {
            return childp->isMultiCycleSva() || VN_IS(childp, Implication)
                   || VN_IS(childp, ExprStmt) || VN_IS(childp, PExpr);
        });
    }
    static AstNodeExpr* cloneBoolean(AstNodeExpr* nodep) {
        if (!isBooleanSequenceOp(nodep)) { return nodep->cloneTreePure(false); }
        const AstNodeBiop* const opp = VN_AS(nodep, NodeBiop);
        AstNodeExpr* const lhsp = cloneBoolean(opp->lhsp());
        AstNodeExpr* const rhsp = cloneBoolean(opp->rhsp());
        FileLine* const flp = nodep->fileline();
        if (VN_IS(nodep, SOr)) return new AstLogOr{flp, lhsp, rhsp};
        return new AstLogAnd{flp, lhsp, rhsp};
    }

    // Build merge vertex for SOr / LogOr: both branches feed into one vertex.
    BuildResult buildOrMerge(AstNodeExpr* lhsp, AstNodeExpr* rhsp, SvaStateVertex* entryVtxp,
                             FileLine* flp, bool wantBoolLeaf) {
        // A disjunction operand of a body disjunction is a body leaf too, e.g. x || y || z
        VL_RESTORER(m_wantBoolLeaf);
        m_wantBoolLeaf = wantBoolLeaf;
        const BuildResult lhs = buildExpr(lhsp, entryVtxp);
        const BuildResult rhs = buildExpr(rhsp, entryVtxp);
        if (!lhs.valid() || !rhs.valid()) {  // LCOV_EXCL_START -- sub-build fail bail
            freeUnlinkedCondp(lhs.finalCondp);
            freeUnlinkedCondp(rhs.finalCondp);
            return BuildResult::fail(lhs.errorEmitted || rhs.errorEmitted);
        }  // LCOV_EXCL_STOP
        // IEEE 1800-2023 16.14.3: a cover sequence counts every end-of-match. A
        // sequence operand of 'or' can end more than once, but only its final
        // end reaches the merge vertex below, so reject sequence operands rather
        // than under-count. Plain boolean disjunction has one end per cycle and
        // is handled by the OR-fold.
        const bool booleanOnly = lhs.termVertexp == entryVtxp && lhs.finalCondp
                                 && rhs.termVertexp == entryVtxp && rhs.finalCondp;
        if (m_isCoverSeq && !booleanOnly) {
            warnEndpointUnsupported(flp, "a sequence operand of 'or'");
            freeUnlinkedCondp(lhs.finalCondp);
            freeUnlinkedCondp(rhs.finalCondp);
            return BuildResult::failWithError();
        }
        if (booleanOnly && wantBoolLeaf) {
            if (isPlainBoolean(lhs.finalCondp) && isPlainBoolean(rhs.finalCondp)) {
                // As a |-> / |=> or top-level body, a disjunction of two plain booleans must
                // be able to reject: return it as a boolean finalCondp. The merge vertex
                // below drops the attempt silently when both operands are false.
                AstNodeExpr* const orCondp
                    = new AstLogOr{flp, lhs.finalCondp->cloneTreePure(false),
                                   rhs.finalCondp->cloneTreePure(false)};
                freeUnlinkedCondp(lhs.finalCondp);
                freeUnlinkedCondp(rhs.finalCondp);
                return {entryVtxp, orCondp, {}};
            }
        }
        SvaStateVertex* const mergeVtxp = scopedCreateVertex();
        if (booleanOnly) {
            UASSERT_OBJ(lhs.finalCondp && rhs.finalCondp, lhsp,
                        "Single-cycle SOr operands must have finalCondp");
            guardedLink(
                entryVtxp, mergeVtxp,
                new AstLogOr{flp, sampledClone(lhs.finalCondp), sampledClone(rhs.finalCondp)});
        } else {
            guardedLink(lhs.termVertexp, mergeVtxp, sampledClone(lhs.finalCondp));
            guardedLink(rhs.termVertexp, mergeVtxp, sampledClone(rhs.finalCondp));
        }
        freeUnlinkedCondp(lhs.finalCondp);
        freeUnlinkedCondp(rhs.finalCondp);
        return {mergeVtxp, nullptr, {}};
    }

    // Build done-latch combiner for SAnd/SIntersect (IEEE 1800-2023 16.9.5).
    BuildResult buildAndCombiner(AstNodeExpr* lhsExprp, AstNodeExpr* rhsExprp,
                                 SvaStateVertex* entryVtxp, FileLine* flp, bool wantBoolLeaf) {
        // An operand of a body conjunction is a body leaf too, e.g. p and (q || c)
        VL_RESTORER(m_wantBoolLeaf);
        m_wantBoolLeaf = wantBoolLeaf;
        // Snapshot-restore scope so LHS liveness does not leak into RHS.
        const bool savedScope = m_inUnboundedScope;
        const BuildResult lhs = buildExpr(lhsExprp, entryVtxp);
        const bool lhsScope = m_inUnboundedScope;
        m_inUnboundedScope = savedScope;
        const BuildResult rhs = buildExpr(rhsExprp, entryVtxp);
        const bool rhsScope = m_inUnboundedScope;
        m_inUnboundedScope = savedScope || lhsScope || rhsScope;
        if (!lhs.valid() || !rhs.valid()) {  // LCOV_EXCL_START -- sub-build fail bail
            freeUnlinkedCondp(lhs.finalCondp);
            freeUnlinkedCondp(rhs.finalCondp);
            return BuildResult::fail(lhs.errorEmitted || rhs.errorEmitted);
        }  // LCOV_EXCL_STOP

        // Single-cycle operands: use boolean AND (done-latch would fire across cycles).
        // If both operands stayed at entry, they must be boolean leaves which
        // buildExpr returns with finalCondp=nodep (non-null).
        if (lhs.termVertexp == entryVtxp && rhs.termVertexp == entryVtxp) {
            UASSERT_OBJ(lhs.finalCondp && rhs.finalCondp, lhsExprp,
                        "Single-cycle SAnd operands must have finalCondp");
            AstNodeExpr* const condp = new AstLogAnd{flp, lhs.finalCondp->cloneTreePure(false),
                                                     rhs.finalCondp->cloneTreePure(false)};
            freeUnlinkedCondp(lhs.finalCondp);
            freeUnlinkedCondp(rhs.finalCondp);
            return {entryVtxp, condp, {}};
        }
        // Range-delay mid-window sources in either sub-branch would need
        // to be folded into the latch's match-now signal, which the
        // current combiner does not support.
        if (!lhs.midSources.empty() || !rhs.midSources.empty()) {
            flp->v3warn(E_UNSUPPORTED,
                        "Unsupported: ranged cycle delay in an operand of property 'and'");
            freeUnlinkedCondp(lhs.finalCondp);
            freeUnlinkedCondp(rhs.finalCondp);
            return BuildResult::failWithError();
        }
        SvaStateVertex* const combVtxp = scopedCreateVertex();
        combVtxp->m_isAndCombiner = true;
        combVtxp->m_andLhsTermp = lhs.termVertexp;
        combVtxp->m_andRhsTermp = rhs.termVertexp;
        if (lhs.finalCondp) combVtxp->m_andLhsCondp = lhs.finalCondp->cloneTreePure(false);
        if (rhs.finalCondp) combVtxp->m_andRhsCondp = rhs.finalCondp->cloneTreePure(false);
        if (lhs.termVertexp->m_isUnbounded || rhs.termVertexp->m_isUnbounded) {
            combVtxp->m_isUnbounded = true;
        }
        // Wire terminal-boolean rejects to a dedicated sink so each side can fail
        // the AND independently. Skip for liveness or single-cycle operands
        // (single-cycle termVertexp == entryVtxp would fire every cycle).
        if (!combVtxp->m_isUnbounded) {
            bool needSink = false;
            const bool lhsMultiCycle = (lhs.termVertexp != entryVtxp);
            const bool rhsMultiCycle = (rhs.termVertexp != entryVtxp);
            if (lhs.finalCondp && lhsMultiCycle && !lhs.termVertexp->m_isUnbounded) {
                needSink = true;
            }
            if (rhs.finalCondp && rhsMultiCycle && !rhs.termVertexp->m_isUnbounded) {
                needSink = true;
            }
            if (needSink) {
                SvaStateVertex* const sinkVtxp = m_graph.createStateVertex();
                sinkVtxp->m_isRejectSink = true;
                if (lhs.finalCondp && lhsMultiCycle && !lhs.termVertexp->m_isUnbounded) {
                    SvaTransEdge* const ep
                        = m_graph.addLink(lhs.termVertexp, sinkVtxp, sampledClone(lhs.finalCondp));
                    ep->m_rejectOnFail = true;
                }
                if (rhs.finalCondp && rhsMultiCycle && !rhs.termVertexp->m_isUnbounded) {
                    SvaTransEdge* const ep
                        = m_graph.addLink(rhs.termVertexp, sinkVtxp, sampledClone(rhs.finalCondp));
                    ep->m_rejectOnFail = true;
                }
            }
        }
        freeUnlinkedCondp(lhs.finalCondp);
        freeUnlinkedCondp(rhs.finalCondp);
        return {combVtxp, nullptr, {}};
    }

    // Lower `seq1 within seq2` (IEEE 1800-2023 16.9.10) as:
    //   (OR_{i in 0..slack} 1 ##i seq1 ##(slack-i) 1) intersect seq2
    // Both operands must have fixed length (no ranged cycle delays).
    // The OR lives inside a single SIntersect so one AndCombiner done-latch
    // serves all offsets; lifting it out would double-count matches where
    // multiple offsets accept on the same seq2 end cycle.
    BuildResult buildSWithin(AstSWithin* nodep, SvaStateVertex* entryVtxp,
                             bool isTopLevelStep = false) {
        const int innerLen = fixedLength(nodep->lhsp());
        const int outerLen = fixedLength(nodep->rhsp());
        if (innerLen < 0 || outerLen < 0) {
            nodep->v3warn(E_UNSUPPORTED, "Unsupported: within with ranged cycle-delay operand");
            return BuildResult::failWithError();
        }
        if (innerLen > outerLen) {
            return buildNeverMatchIntersect(
                nodep, entryVtxp, isTopLevelStep,
                "the inner sequence is longer than the outer sequence");
        }
        FileLine* const flp = nodep->fileline();
        const int slack = outerLen - innerLen;
        AstNodeExpr* innerOrp = nullptr;
        for (int i = 0; i <= slack; ++i) {
            const int postPad = slack - i;
            AstNodeExpr* branchp = nodep->lhsp()->cloneTreePure(false);
            if (i > 0) {
                AstConst* const prePadp = new AstConst{flp, AstConst::BitTrue{}};
                AstDelay* const delayp
                    = new AstDelay{flp, new AstConst{flp, static_cast<uint32_t>(i)}, true};
                AstSExpr* const wrappedp = new AstSExpr{flp, prePadp, delayp, branchp};
                wrappedp->dtypeSetBit();
                branchp = wrappedp;
            }
            if (postPad > 0) {
                AstConst* const postTruep = new AstConst{flp, AstConst::BitTrue{}};
                AstDelay* const delayp
                    = new AstDelay{flp, new AstConst{flp, static_cast<uint32_t>(postPad)}, true};
                AstSExpr* const wrappedp = new AstSExpr{flp, branchp, delayp, postTruep};
                wrappedp->dtypeSetBit();
                branchp = wrappedp;
            }
            innerOrp = innerOrp ? static_cast<AstNodeExpr*>(new AstSOr{flp, innerOrp, branchp})
                                : branchp;
        }
        AstNodeExpr* const outerClonep = nodep->rhsp()->cloneTreePure(false);
        AstNodeExpr* const combinedp = new AstSIntersect{flp, innerOrp, outerClonep};
        BuildResult result = buildExpr(combinedp, entryVtxp, isTopLevelStep);
        VL_DO_DANGLING(combinedp->deleteTree(), combinedp);
        // When both operands are plain booleans, buildAndCombiner returns a
        // freshly-allocated AstAnd as finalCondp with no parent. Callers up
        // the chain clone-and-discard finalCondp, so leave it parent-less and
        // it leaks; anchor it in the graph now via an edge.
        if (result.valid() && result.finalCondp && !result.finalCondp->backp()) {
            SvaStateVertex* const wrapVtxp = scopedCreateVertex();
            guardedLink(result.termVertexp, wrapVtxp, sampled(result.finalCondp));
            result = {wrapVtxp, nullptr, result.midSources};
        }
        return result;
    }

public:
    using FixedChecks = std::map<int, std::vector<AstNodeExpr*>>;  // Leaf checks by clock offset

private:
    struct FixedGuard final {
        AstNodeExpr* condp;  // Borrowed guard condition
        int length;  // Number of preceding ticks at its endpoint
        int end;
    };
    // Collect fixed-delay leaves and, for a ranged suffix, guard intervals.
    static bool flattenFixedSeq(AstNodeExpr* nodep, int baseOffset, FixedChecks& out,
                                std::vector<FixedGuard>* guardsp = nullptr) {
        if (AstSExpr* const sexprp = VN_CAST(nodep, SExpr)) {
            AstDelay* const delayp = VN_CAST(sexprp->delayp(), Delay);
            if (!delayp || !delayp->isCycleDelay() || delayp->isUnbounded()) return false;
            const unsigned delayCycles = getConstUInt(delayp->lhsp());
            if (delayp->isRangeDelay() && getConstUInt(delayp->rhsp()) != delayCycles)
                return false;
            int preLen = 0;
            if (AstNodeExpr* const prep = sexprp->preExprp()) {
                if (!flattenFixedSeq(prep, baseOffset, out, guardsp)) return false;
                preLen = fixedLength(prep);
                if (preLen < 0) return false;
            }
            return flattenFixedSeq(sexprp->exprp(), baseOffset + preLen + delayCycles, out,
                                   guardsp);
        }
        if (AstSThroughout* const throughp = VN_CAST(nodep, SThroughout)) {
            const int length = fixedLength(throughp->rhsp());
            if (!guardsp || length < 0
                || !flattenFixedSeq(throughp->rhsp(), baseOffset, out, guardsp))
                return false;
            guardsp->push_back({throughp->lhsp(), length, baseOffset + length});
            return true;
        }
        if (nodep->isMultiCycleSva()) return false;
        out[baseOffset].push_back(nodep);
        return true;
    }

public:
    static bool methodChecks(AstNodeExpr* nodep, FixedChecks& checks) {
        if (!flattenFixedSeq(nodep, 0, checks)) return false;
        for (const auto& stage : checks) {
            for (const AstNodeExpr* const condp : stage.second) {
                if (!isPlainBoolean(condp)) return false;
            }
        }
        return true;
    }

private:
    // Number of consecutive true samples preceding the current clock, saturated at length.
    // A long throughout interval uses one counter regardless of its width.
    AstNodeExpr* fixedGuardEndp(const FixedGuard& guard) {
        AstNodeExpr* const condp = guard.condp->cloneTreePure(false);
        if (!guard.length) return condp;
        FileLine* const flp = condp->fileline();
        const int width = V3Number::log2b(guard.length) + 1;
        AstNodeDType* const dtypep = m_modp->findBitDType(width, width, VSigning::UNSIGNED);
        AstVar* const countp
            = new AstVar{flp, VVarType::MODULETEMP, m_propTempNames.get("Guard"), dtypep};
        countp->lifetime(VLifetime::STATIC_EXPLICIT);
        m_modp->addStmtsp(countp);
        AstNodeExpr* const enoughp = new AstGte{flp, new AstVarRef{flp, countp, VAccess::READ},
                                                newTypedConstp(flp, dtypep, guard.length)};
        AstNodeExpr* const incp = new AstAdd{flp, new AstVarRef{flp, countp, VAccess::READ},
                                             newTypedConstp(flp, dtypep, 1)};
        AstNodeExpr* const satp = new AstCond{flp, enoughp->cloneTreePure(false),
                                              newTypedConstp(flp, dtypep, guard.length), incp};
        AstNodeExpr* const nextp = new AstCond{flp, sampled(condp->cloneTreePure(false)), satp,
                                               newTypedConstp(flp, dtypep, 0)};
        m_modp->addStmtsp(newAssertAlways(
            flp, VAlwaysKwd::ALWAYS, m_clockp->cloneTree(false),
            new AstAssignDly{flp, new AstVarRef{flp, countp, VAccess::WRITE}, nextp}));
        return new AstLogAnd{flp, condp, enoughp};
    }

    // Boolean match of a fixed-length sequence evaluated on its endpoint.
    AstNodeExpr* fixedEndMatchp(AstNodeExpr* seqp, int length) {
        FixedChecks checks;
        std::vector<FixedGuard> guards;
        if (!flattenFixedSeq(seqp, 0, checks, &guards)) return nullptr;
        FileLine* const flp = seqp->fileline();
        AstNodeExpr* condp = nullptr;
        const auto addCheck = [&](AstNodeExpr* checkp, int offset) {
            if (offset < length) {
                AstPast* const pastp = new AstPast{
                    flp, checkp, new AstConst{flp, static_cast<uint32_t>(length - offset)},
                    m_clockp->cloneTree(false), true};
                pastp->dtypeFrom(checkp);
                checkp = pastp;
            }
            condp = condp ? new AstLogAnd{flp, condp, checkp} : checkp;
        };
        for (const auto& entry : checks) {
            for (AstNodeExpr* const leafp : entry.second) {
                addCheck(leafp->cloneTreePure(false), entry.first);
            }
        }
        for (const FixedGuard& guard : guards) addCheck(fixedGuardEndp(guard), guard.end);
        return condp;
    }

    AstSExpr* rangedFixedEndp(AstSExpr* sexprp) {
        AstNodeExpr* const rhsp = sexprp->exprp();
        if (!rhsp->isMultiCycleSva()) return nullptr;
        const int length = fixedLength(rhsp);
        if (length <= 0) return nullptr;
        AstDelay* const delayp = VN_AS(sexprp->delayp(), Delay);
        const uint32_t last
            = getConstUInt(delayp->isUnbounded() ? delayp->lhsp() : delayp->rhsp());
        if (last > std::numeric_limits<uint32_t>::max() - static_cast<uint32_t>(length)) {
            return nullptr;
        }
        FileLine* const flp = sexprp->fileline();
        AstNodeExpr* const condp = fixedEndMatchp(rhsp, length);
        if (!condp) return nullptr;
        AstDelay* const shiftedp
            = new AstDelay{flp, new AstConst{flp, getConstUInt(delayp->lhsp()) + length}, true};
        shiftedp->rhsp(delayp->isUnbounded() ? delayp->rhsp()->cloneTree(false)
                                             : static_cast<AstNodeExpr*>(new AstConst{
                                                   flp, getConstUInt(delayp->rhsp()) + length}));
        AstSExpr* const endp = new AstSExpr{
            flp, sexprp->preExprp() ? sexprp->preExprp()->cloneTree(false) : nullptr, shiftedp,
            condp};
        endp->dtypeSetBit();
        return endp;
    }

    // Conjoin two equal-length fixed sequences into one: at each clock offset
    // AND the boolean checks of both operands (IEEE 1800-2023 16.9.6 -- both
    // operands match the same window). Returns null if either operand is not a
    // plain fixed sequence of boolean leaves.
    static AstNodeExpr* conjoinFixedSeqs(AstNodeExpr* lhsp, AstNodeExpr* rhsp, FileLine* flp) {
        FixedChecks checks;
        if (!flattenFixedSeq(lhsp, 0, checks) || !flattenFixedSeq(rhsp, 0, checks)) return nullptr;
        return buildFixedSeqp(checks, flp);
    }

    static AstNodeExpr* buildFixedSeqp(const FixedChecks& checks, FileLine* flp) {
        if (checks.empty()) return nullptr;
        AstNodeExpr* resultp = nullptr;
        int prevOffset = 0;
        for (const auto& offsetChecks : checks) {
            const int offset = offsetChecks.first;
            AstNodeExpr* condp = nullptr;
            for (AstNodeExpr* const leafp : offsetChecks.second) {
                AstNodeExpr* const clonep = cloneBoolean(leafp);
                if (!condp) {
                    condp = clonep;
                } else {
                    condp = new AstLogAnd{flp, condp, clonep};
                    condp->dtypeSetBit();
                }
            }
            if (!resultp) {
                if (offset > 0) {
                    AstDelay* const delayp = new AstDelay{
                        flp, new AstConst{flp, static_cast<uint32_t>(offset)}, /*isCycle=*/true};
                    resultp
                        = new AstSExpr{flp, new AstConst{flp, AstConst::BitTrue{}}, delayp, condp};
                    resultp->dtypeSetBit();
                } else {
                    resultp = condp;
                }
            } else {
                AstDelay* const delayp = new AstDelay{
                    flp, new AstConst{flp, static_cast<uint32_t>(offset - prevOffset)},
                    /*isCycle=*/true};
                resultp = new AstSExpr{flp, resultp, delayp, condp};
                resultp->dtypeSetBit();
            }
            prevOffset = offset;
        }
        return resultp;
    }

    // `seq` is a simple ranged sequence `start ##[m:n] end` (start/end boolean,
    // start may be absent). Used to collapse a both-variable intersect to one
    // ranged delay.
    struct SimpleRanged final {
        bool ok = false;
        AstNodeExpr* startp = nullptr;  // may be null (absent start)
        AstNodeExpr* endp = nullptr;
    };
    static SimpleRanged asSimpleRanged(AstNodeExpr* nodep) {
        AstSExpr* const sexprp = VN_CAST(nodep, SExpr);
        if (!sexprp) return {};
        AstDelay* const delayp = VN_CAST(sexprp->delayp(), Delay);
        if (!delayp || !delayp->isCycleDelay() || !delayp->isRangeDelay() || delayp->isUnbounded())
            return {};
        if (getConstUInt(delayp->lhsp()) == getConstUInt(delayp->rhsp())) return {};
        AstNodeExpr* const prep = sexprp->preExprp();
        if (prep && fixedLength(prep) != 0) return {};
        if (fixedLength(sexprp->exprp()) != 0) return {};
        return {true, prep, sexprp->exprp()};
    }

    // Build the NFA for a synthesized intersect lowering tree, then free it.
    // buildExpr returns the terminal condition (finalCondp) by reference into the
    // tree; detach a clone so the tree can be freed here. The graph already holds
    // clones/hoists of every edge condition, so nothing else dangles.
    BuildResult buildFromLoweringTree(AstNodeExpr* treep, SvaStateVertex* entryVtxp,
                                      bool isTopLevelStep) {
        BuildResult result = buildExpr(treep, entryVtxp, isTopLevelStep);
        if (result.valid() && result.finalCondp) {
            result.finalCondp = result.finalCondp->cloneTreePure(false);
        }
        VL_DO_DANGLING(treep->deleteTree(), treep);
        return result;
    }

    // Empty common-length intersection -- unequal fixed lengths, or disjoint
    // ranged lengths. IEEE 1800-2023 16.9.6 requires both operands to match
    // over a window of the same length, so with no common length the intersect
    // simply never matches. This is legal (matching nothing), not an error, so
    // lower to a constant false rather than rejecting legal code.
    BuildResult buildNeverMatchIntersect(AstNodeExpr* nodep, SvaStateVertex* entryVtxp,
                                         bool isTopLevelStep, const char* reason) {
        nodep->v3warn(NEVERMATCH, "Sequence can never match because " << reason << ".");
        AstNodeExpr* const falsep = new AstConst{nodep->fileline(), AstConst::BitFalse{}};
        return buildFromLoweringTree(falsep, entryVtxp, isTopLevelStep);
    }

    // Lower `seq1 intersect seq2` when an operand's match length varies
    // (IEEE 1800-2023 16.9.6: both match over one window, equal start and end).
    // The common length range is [lo,hi] = intersection of the two operands'
    // achievable lengths. The equal-length combiner is avoided -- it mis-handles
    // operands with an internal boolean check -- by lowering to plain sequences:
    //  - lo == hi (one shared length, e.g. one fixed + one ranged operand):
    //    pin each operand to that length and conjoin them cycle-by-cycle into a
    //    single fixed sequence.
    //  - lo < hi with simple `bool ##[m:n] bool` operands: collapse to one
    //    ranged delay `(start1 & start2) ##[lo:hi] (end1 & end2)`. (An OR of
    //    per-length branches cannot reject correctly -- a single missed length
    //    would fail the whole intersect, cf. Lesson 48.)
    //  - otherwise unsupported (clean error, not the legacy fall-through crash).
    BuildResult buildVarLenIntersect(AstSIntersect* nodep, SvaStateVertex* entryVtxp,
                                     bool isTopLevelStep) {
        const std::pair<int, int> lhsRange = lengthRange(nodep->lhsp());
        const std::pair<int, int> rhsRange = lengthRange(nodep->rhsp());
        if (lhsRange.first < 0 || rhsRange.first < 0) {
            nodep->v3warn(E_UNSUPPORTED,
                          "Unsupported: intersect with this variable-length operand");
            return BuildResult::failWithError();
        }
        const int lo = std::max(lhsRange.first, rhsRange.first);
        const int hi = std::min(lhsRange.second, rhsRange.second);
        if (lo > hi) {
            // Disjoint length ranges share no common length -> never matches.
            return buildNeverMatchIntersect(nodep, entryVtxp, isTopLevelStep,
                                            "intersect operands have no common length");
        }
        FileLine* const flp = nodep->fileline();
        if (lo == hi) {
            AstNodeExpr* const lp = realizeAtLength(nodep->lhsp(), lo, lhsRange.first);
            AstNodeExpr* const rp = realizeAtLength(nodep->rhsp(), lo, rhsRange.first);
            AstNodeExpr* const conjp = conjoinFixedSeqs(lp, rp, flp);
            VL_DO_DANGLING(lp->deleteTree(), lp);
            VL_DO_DANGLING(rp->deleteTree(), rp);
            if (!conjp) {
                nodep->v3warn(E_UNSUPPORTED,
                              "Unsupported: intersect operand is not a plain boolean sequence");
                return BuildResult::failWithError();
            }
            return buildFromLoweringTree(conjp, entryVtxp, isTopLevelStep);
        }
        const SimpleRanged sl = asSimpleRanged(nodep->lhsp());
        const SimpleRanged sr = asSimpleRanged(nodep->rhsp());
        if (!sl.ok || !sr.ok) {
            nodep->v3warn(E_UNSUPPORTED,
                          "Unsupported: intersect of two sequences that each vary in length over a"
                          " range with internal structure");
            return BuildResult::failWithError();
        }
        const auto andBool = [&](AstNodeExpr* ap, AstNodeExpr* bp) -> AstNodeExpr* {
            AstNodeExpr* const aClonep
                = ap ? ap->cloneTreePure(false) : new AstConst{flp, AstConst::BitTrue{}};
            AstNodeExpr* const bClonep
                = bp ? bp->cloneTreePure(false) : new AstConst{flp, AstConst::BitTrue{}};
            AstLogAnd* const andp = new AstLogAnd{flp, aClonep, bClonep};
            andp->dtypeSetBit();
            return andp;
        };
        AstDelay* const delayp = new AstDelay{flp, new AstConst{flp, static_cast<uint32_t>(lo)},
                                              /*isCycle=*/true};
        delayp->rhsp(new AstConst{flp, static_cast<uint32_t>(hi)});
        AstSExpr* const reducedp
            = new AstSExpr{flp, andBool(sl.startp, sr.startp), delayp, andBool(sl.endp, sr.endp)};
        reducedp->dtypeSetBit();
        return buildFromLoweringTree(reducedp, entryVtxp, isTopLevelStep);
    }

    AstNodeExpr* choicePredicate(AstNodeExpr* nodep) {
        if (!nodep || !isBooleanSequenceOp(nodep)) return nodep;
        AstNodeExpr* const predp = cloneBoolean(nodep);
        m_choicePredicates.pushDeletep(predp);
        return predp;
    }

    SvaStateVertex* guardedChoice(AstNodeExpr* earlyp, AstNodeExpr* fixedp,
                                  const std::vector<AstNodeExpr*>& startGates,
                                  SvaStateVertex* entryp) {
        bool unbounded = false;
        if (const AstSExpr* const seqp = VN_CAST(earlyp, SExpr)) {
            const AstDelay* const delayp = VN_CAST(seqp->delayp(), Delay);
            if (seqp->preExprp() || !delayp || !delayp->isCycleDelay()
                || getConstUInt(delayp->lhsp()) != 0)
                return nullptr;
            unbounded = delayp->isUnbounded();
            if (!unbounded && delayp->isRangeDelay() && getConstUInt(delayp->rhsp()) != 0)
                return nullptr;
            earlyp = seqp->exprp();
        }
        if (!isBooleanSequence(earlyp) || (!fixedp && !unbounded)) return nullptr;

        AstNodeExpr* latep = nullptr;
        unsigned delay = 0;
        if (fixedp) {
            const AstSExpr* const fixedSeqp = VN_CAST(fixedp, SExpr);
            if (!fixedSeqp || !isBooleanSequence(fixedSeqp->exprp())) return nullptr;
            if (fixedSeqp->preExprp()) {
                const AstConst* const prep = VN_CAST(fixedSeqp->preExprp(), Const);
                if (!prep || !prep->isOne()) return nullptr;
            }
            const AstDelay* const fixedDelayp = VN_CAST(fixedSeqp->delayp(), Delay);
            if (!fixedDelayp || !fixedDelayp->isCycleDelay() || fixedDelayp->isUnbounded())
                return nullptr;
            delay = getConstUInt(fixedDelayp->lhsp());
            if (!delay
                || (fixedDelayp->isRangeDelay() && getConstUInt(fixedDelayp->rhsp()) != delay))
                return nullptr;
            latep = fixedSeqp->exprp();
        }

        auto& choice = m_graph.m_choice;
        // A one-tick conjunct may reject a new start, but cannot reject an older attempt.
        for (AstNodeExpr* const gatep : startGates) {
            AstNodeExpr* const predp = cloneBoolean(gatep);
            choice.requiredp = choice.requiredp
                                   ? new AstLogAnd{gatep->fileline(), choice.requiredp, predp}
                                   : predp;
        }
        if (choice.requiredp) m_choicePredicates.pushDeletep(choice.requiredp);
        choice.unbounded = unbounded;
        earlyp = choicePredicate(earlyp);
        choice.earlyp = earlyp;
        choice.latep = choicePredicate(latep);
        choice.entryp = entryp;
        if (!fixedp) return entryp;
        choice.duep = scopedCreateVertex();
        FileLine* const flp = fixedp->fileline();
        AstNodeExpr* enterp = new AstLogNot{flp, sampledClone(earlyp)};
        if (choice.requiredp) enterp = new AstLogAnd{flp, sampledClone(choice.requiredp), enterp};
        if (choice.guardp) enterp = new AstLogAnd{flp, sampledClone(choice.guardp), enterp};
        m_graph.addClockedEdge(entryp, choice.duep, enterp);
        if (delay > 1) {
            choice.duep->m_isFixedDelayRing = true;
            choice.duep->m_delayRingSize = delay;
            AstNodeExpr* clearp = choice.guardp
                                      ? new AstLogNot{flp, choice.guardp->cloneTreePure(false)}
                                      : nullptr;
            if (choice.unbounded) {
                AstNodeExpr* const hitp = earlyp->cloneTreePure(false);
                clearp = clearp ? new AstLogOr{flp, clearp, hitp} : hitp;
            }
            choice.duep->m_abortClearp = clearp;
        }
        return choice.duep;
    }

    SvaStateVertex* terminalChoice(AstNodeExpr* exprp, SvaStateVertex* entryp) {
        std::vector<AstNodeExpr*> startGates;
        while (AstSAnd* const andp = VN_CAST(exprp, SAnd)) {
            AstNodeExpr* gatep = andp->lhsp();
            exprp = andp->rhsp();
            if (!isBooleanSequence(gatep)) {
                std::swap(gatep, exprp);
                if (!isBooleanSequence(gatep)) return nullptr;
            }
            startGates.push_back(gatep);
        }
        if (AstSOr* const orp = VN_CAST(exprp, SOr)) {
            if (SvaStateVertex* const endp
                = guardedChoice(orp->lhsp(), orp->rhsp(), startGates, entryp))
                return endp;
            return guardedChoice(orp->rhsp(), orp->lhsp(), startGates, entryp);
        }
        if (!startGates.empty()) return nullptr;
        return guardedChoice(exprp, nullptr, startGates, entryp);
    }

    BuildResult buildThroughout(AstSThroughout* nodep, SvaStateVertex* entryVtxp,
                                bool isTopLevelStep, bool wantBoolLeaf) {
        // The operand of a body 'throughout' is a body leaf too, e.g. w throughout (q || c)
        VL_RESTORER(m_wantBoolLeaf);
        m_wantBoolLeaf = wantBoolLeaf;
        // The guard stack scopes what the operand creates. entryVtxp predates that scope, so
        // it is guarded explicitly to reject a guard that is false on the first tick.
        AstNodeExpr* const guardp = m_graph.addGuard(nodep->lhsp()->cloneTreePure(false));
        entryVtxp->m_guardps.push_back(guardp);
        m_temporalGuardStack.push_back(guardp);
        const BuildResult result = buildExpr(nodep->rhsp(), entryVtxp, isTopLevelStep);
        m_temporalGuardStack.pop_back();
        return result;
    }

    // until / until_with per IEEE 1800-2023 16.12.12.
    // Topology: combinational wait vertex with self-feeding state register.
    //   entry  --link[T]--> waitC
    //   waitR  --link[T]--> waitC                          (back-loop)
    //   waitC  --edge[##1, sampled(p) && !sampled(q)]--> waitR  (continue)
    //   waitC  --link[REQUIRE, rejectOnFail]--> sink            (per-cycle fail)
    //   waitC  --link[T]--> match  (added by wireMatchAndMidSources;
    //                               accept condition rides via finalCondp)
    // waitC is m_isUnbounded so the terminal-match link contributes only to
    // terminalActive, not to rejectBase (which would otherwise spuriously fire
    // every cycle q is false). Per-cycle reject comes from the explicit
    // rejectOnFail link to the sink vertex.
    //
    // Non-overlapping (p until q):
    //   REQUIRE = sampled(p) || sampled(q)   accept = sampled(q)
    // Overlapping (p until_with q):
    //   REQUIRE = sampled(p)                 accept = sampled(p) && sampled(q)
    // Strong forms use the same checks and mark the registered wait state as
    // an end-of-simulation liveness obligation.
    BuildResult buildUntil(AstUntil* nodep, SvaStateVertex* entryVtxp, bool isTopLevelStep) {
        FileLine* const flp = nodep->fileline();
        if (!isTopLevelStep) {
            nodep->v3warn(E_UNSUPPORTED, "Unsupported: '" << nodep->verilogKwd()
                                                          << "' in complex property expression");
            return BuildResult::failWithError();
        }
        AstNodeExpr* const lhsp = nodep->lhsp();
        AstNodeExpr* const rhsp = nodep->rhsp();
        const auto hasSeq = [](const AstNodeExpr* ep) {
            return ep->exists([](const AstNodeExpr* np) { return np->isMultiCycleSva(); });
        };
        if (hasSeq(lhsp) || hasSeq(rhsp)) {
            nodep->v3warn(E_UNSUPPORTED, "Unsupported: '" << nodep->verilogKwd()
                                                          << "' in complex property expression");
            return BuildResult::failWithError();
        }

        const bool ov = nodep->isOverlapping();
        AstNodeExpr* const lhsBitp = nodep->lhsp();
        AstNodeExpr* const rhsBitp = nodep->rhsp();
        // p hoist count: continue, require (ov: 1 use; nov: 1 use). At least 2 uses.
        AstVar* const pHoistp = tryHoistSampled(lhsBitp, flp, 2);
        // q hoist count: continue (1) + require nov (1) = 2; ov: continue only (1).
        AstVar* const qHoistp = ov ? nullptr : tryHoistSampled(rhsBitp, flp, 2);

        SvaStateVertex* const waitCp = scopedCreateVertex();
        SvaStateVertex* const waitRp = scopedCreateVertex();
        waitCp->m_isUnbounded = true;
        waitRp->m_strongPending = nodep->isStrong() && !m_noEosFailure;

        // Entry and back-loop Links carry no condition; throughout-folding still applies.
        guardedLink(entryVtxp, waitCp);
        guardedLink(waitRp, waitCp);

        // Continue clocked edge: p && !q advances to next-cycle wait.
        AstNodeExpr* const contCondp
            = new AstLogAnd{flp, sampledRefOrClone(pHoistp, lhsBitp, flp),
                            new AstLogNot{flp, sampledRefOrClone(qHoistp, rhsBitp, flp)}};
        guardedEdge(waitCp, waitRp, contCondp);

        // Reject sink: fires when require-condition is false.
        SvaStateVertex* const sinkVtxp = m_graph.createStateVertex();
        sinkVtxp->m_isRejectSink = true;
        AstNodeExpr* requireCondp;
        if (ov) {
            requireCondp = sampledRefOrClone(pHoistp, lhsBitp, flp);
        } else {
            requireCondp = new AstLogOr{flp, sampledRefOrClone(pHoistp, lhsBitp, flp),
                                        sampledRefOrClone(qHoistp, rhsBitp, flp)};
        }
        SvaTransEdge* const rejEdgep = m_graph.addLink(waitCp, sinkVtxp, requireCondp);
        rejEdgep->m_rejectOnFail = true;

        // Accept condition rides via finalCondp; assembleResult $sampled-wraps it.
        AstNodeExpr* acceptCondp;
        if (ov) {
            acceptCondp
                = new AstLogAnd{flp, lhsBitp->cloneTreePure(false), rhsBitp->cloneTreePure(false)};
        } else {
            acceptCondp = rhsBitp->cloneTreePure(false);
        }
        return {waitCp, acceptCondp, {}};
    }

    // IEEE 1800-2023 16.12.14 property abort operators. Sync and async share
    // the same NFA encoding: AstSampled already gives matured values at every
    // maturing clocking event, and async firing "between clocks" is not
    // observable in a cycle-based model. VAbortKind selects accept vs reject
    // verdict (sync vs async only changes the user-visible spelling).

    // Build `condp && !outer_1 && !outer_2 ...` (unsampled).
    AstNodeExpr* abortFireExpr(AstNodeExpr* condp, FileLine* flp) {
        AstNodeExpr* resultp = condp->cloneTreePure(false);
        for (AstNodeExpr* const op : m_outerAbortStack)
            resultp = new AstLogAnd{flp, resultp, new AstLogNot{flp, op->cloneTreePure(false)}};
        return resultp;
    }

    // True when unguarded ring-wide rejection or a same-tick Link chain already accounts the
    // attempt: a required-step Link covers both outcomes; followed-by pairs both edges.
    static bool chainAccountsSource(const SvaStateVertex* srcp,
                                    const std::unordered_set<const V3GraphEdge*>& preEdges) {
        if (srcp->m_delayRingSize && srcp->m_guardps.empty()) return true;
        for (const V3GraphEdge& edger : srcp->inEdges()) {
            if (preEdges.count(&edger)) continue;
            const SvaTransEdge& tedger = static_cast<const SvaTransEdge&>(edger);
            if (tedger.m_consumesCycle) continue;
            const auto* const fromp = static_cast<const SvaStateVertex*>(tedger.fromVtxp());
            if (fromp->m_abortRejectp) return true;
        }
        bool plainNonSink = false;
        bool markedSink = false;
        for (const V3GraphEdge& edger : srcp->outEdges()) {
            if (preEdges.count(&edger)) continue;
            const SvaTransEdge& tedger = static_cast<const SvaTransEdge&>(edger);
            if (tedger.m_consumesCycle) continue;
            const bool sink = static_cast<const SvaStateVertex*>(tedger.toVtxp())->m_isRejectSink;
            if (tedger.m_rejectOnFail) {
                if (!sink) return true;
                markedSink = true;
            } else if (!sink) {
                if (srcp->m_abortRejectp) return true;
                plainNonSink = true;
            }
        }
        return plainNonSink && markedSink;
    }

    // Reject edge: fires when the source is live and the abort samples true.
    void addAbortRejectEdge(SvaStateVertex* srcp, SvaStateVertex* sinkp, AstNodeExpr* condp,
                            FileLine* flp) {
        AstNodeExpr* const notFirep = new AstLogNot{flp, sampled(abortFireExpr(condp, flp))};
        m_graph.addLink(srcp, sinkp, notFirep)->m_rejectOnFail = true;
        return;
    }

    // On the fire tick: kill body threads; accept kinds also forgive step misses.
    void gateBodyEdgesOnAbort(const std::unordered_set<const V3GraphEdge*>& preEdges,
                              AstNodeExpr* condp, VAbortKind kind, FileLine* flp) {
        for (V3GraphVertex& vtxr : m_graph.m_graph.vertices()) {
            for (V3GraphEdge& edger : vtxr.outEdges()) {
                if (preEdges.count(&edger)) continue;
                SvaTransEdge* const tedgep = static_cast<SvaTransEdge*>(&edger);
                if (tedgep->m_rejectOnFail) {
                    if (!kind.isAccept()) continue;
                    AstNodeExpr* const firep = sampled(abortFireExpr(condp, flp));
                    // The fire satisfies the edge even when one of its guards is false
                    tedgep->andCond(flp, sampledConjunction(flp, tedgep->m_guardps));
                    tedgep->m_guardps.clear();
                    tedgep->m_condp
                        = tedgep->m_condp ? new AstLogOr{flp, tedgep->m_condp, firep} : firep;
                } else if (tedgep->m_consumesCycle) {
                    tedgep->andCond(flp, new AstLogNot{flp, sampled(abortFireExpr(condp, flp))});
                }
            }
        }
    }

    BuildResult buildAbortOn(AstNodeExpr* condp, AstNodeExpr* bodyp, SvaStateVertex* entryVtxp,
                             VAbortKind kind, FileLine* flp, bool isTopLevelStep,
                             bool wantBoolLeaf) {
        // The body of a body abort is a body leaf too, e.g. reject_on(r) (q || c)
        VL_RESTORER(m_wantBoolLeaf);
        m_wantBoolLeaf = wantBoolLeaf;
        // Snapshot pre-body vertices/edges so post-build diff yields the body's sub-NFA.
        std::unordered_set<const V3GraphVertex*> preExisting;
        std::unordered_set<const V3GraphEdge*> preEdges;
        for (V3GraphVertex& vtxr : m_graph.m_graph.vertices()) {
            preExisting.insert(&vtxr);
            for (V3GraphEdge& edger : vtxr.outEdges()) preEdges.insert(&edger);
        }

        m_outerAbortStack.push_back(condp);
        const BuildResult bodyResult = buildExpr(bodyp, entryVtxp, isTopLevelStep);
        m_outerAbortStack.pop_back();
        if (!bodyResult.valid()) return bodyResult;

        gateBodyEdgesOnAbort(preEdges, condp, kind, flp);

        // Live-thread sources for the abort edge: entry + new body vertices,
        // minus reject sinks (they carry reject fuel, not live-thread fuel).
        std::vector<SvaStateVertex*> abortSources;
        abortSources.push_back(entryVtxp);
        for (V3GraphVertex& vtxr : m_graph.m_graph.vertices()) {
            if (preExisting.count(&vtxr)) continue;
            auto* const sp = static_cast<SvaStateVertex*>(&vtxr);
            if (sp->m_delayRingSize || !sp->m_guardps.empty()) {
                AstNodeExpr* const firep = abortFireExpr(condp, flp);
                sp->m_abortClearp
                    = sp->m_abortClearp ? new AstLogOr{flp, sp->m_abortClearp, firep} : firep;
            }
            if (!kind.isAccept()
                && ((sp->m_delayRingSize && sp->m_guardps.empty()) || sp->m_replayAbortReject)) {
                AstNodeExpr* const firep = abortFireExpr(condp, flp);
                sp->m_abortRejectp
                    = sp->m_abortRejectp ? new AstLogOr{flp, sp->m_abortRejectp, firep} : firep;
            }
            if (sp->m_isRejectSink) continue;
            abortSources.push_back(sp);
        }

        if (kind.isAccept()) {
            // Match-only sink fed by $sampled(abort-fire) from every live source;
            // registered as midSource so it never contributes a reject.
            SvaStateVertex* const acceptSinkp = scopedCreateVertex();
            for (SvaStateVertex* const srcp : abortSources)
                guardedLink(srcp, acceptSinkp, sampled(abortFireExpr(condp, flp)));
            std::vector<SvaStateVertex*> midSources = bodyResult.midSources;
            midSources.push_back(acceptSinkp);
            AstNodeExpr* finalCondp = bodyResult.finalCondp;
            if (finalCondp) {
                if (finalCondp->backp()) finalCondp = finalCondp->cloneTreePure(false);
                finalCondp = new AstLogOr{flp, finalCondp, abortFireExpr(condp, flp)};
            }
            return {bodyResult.termVertexp, finalCondp, std::move(midSources)};
        }

        // rejectOnFail treats m_condp as the success condition and fires on
        // !condp, so the edge carries !$sampled(abort-fire).
        SvaStateVertex* const rejectSinkp = m_graph.createStateVertex();
        rejectSinkp->m_isRejectSink = true;
        for (SvaStateVertex* const srcp : abortSources)
            if (!chainAccountsSource(srcp, preEdges))
                addAbortRejectEdge(srcp, rejectSinkp, condp, flp);
        AstNodeExpr* finalCondp = bodyResult.finalCondp;
        if (finalCondp) {
            if (finalCondp->backp()) finalCondp = finalCondp->cloneTreePure(false);
            finalCondp
                = new AstLogAnd{flp, finalCondp, new AstLogNot{flp, abortFireExpr(condp, flp)}};
        }
        return {bodyResult.termVertexp, finalCondp, bodyResult.midSources};
    }

public:
    // Free a dropped sub-result condition that is not linked into the AST
    // (abort folds synthesize unparented finalCondp trees).
    static void freeUnlinkedCondp(AstNodeExpr* condp) {
        if (condp && !condp->backp()) VL_DO_DANGLING(condp->deleteTree(), condp);
    }

    SvaNfaBuilder(SvaGraph& graph, AstNodeModule* modp, AstSenTree* clockp,
                  V3UniqueNames& propTempNames, bool isCoverSeq = false, bool isSeqEvent = false,
                  bool noEosFailure = false)
        : m_graph{graph}
        , m_modp{modp}
        , m_clockp{clockp}
        , m_propTempNames{propTempNames}
        , m_noEosFailure{noEosFailure}
        , m_isCoverSeq{isCoverSeq}
        , m_isSeqEvent{isSeqEvent} {}

    static bool collectConjunct(AstNodeExpr* nodep, FixedChecks& checks) {
        if (AstSAnd* const andp = VN_CAST(nodep, SAnd)) {
            return collectConjunct(andp->lhsp(), checks) && collectConjunct(andp->rhsp(), checks);
        }
        if (isBooleanSequence(nodep)) {
            checks[0].push_back(nodep);
            return true;
        }
        if (!VN_IS(nodep, SExpr) || nodep->exists([](const AstNodeExpr* childp) {
                return VN_IS(childp, Implication) || VN_IS(childp, ExprStmt)
                       || VN_IS(childp, PExpr)
                       || (childp->isMultiCycleSva() && !VN_IS(childp, SExpr));
            }))
            return false;
        return flattenFixedSeq(nodep, 0, checks);
    }
    // Lower fixed conjunctions to one sequence so simultaneous attempts stay
    // independent and each failed step belongs to exactly one start.
    static AstNodeExpr* fixedConjunctionp(AstNodeExpr* nodep) {
        AstSThroughout* const guardp = VN_CAST(nodep, SThroughout);
        AstSAnd* const andp = VN_CAST(guardp ? guardp->rhsp() : nodep, SAnd);
        FixedChecks checks;
        if (!andp || (guardp && !isBooleanSequence(guardp->lhsp()))
            || !collectConjunct(andp, checks))
            return nullptr;
        if (guardp) {
            // With a sparse delay, use the existing interval guard; do not
            // expand a large delay into a condition for every tick.
            if (checks.rbegin()->first + 1U != checks.size()) return nullptr;
            for (auto& step : checks) step.second.push_back(guardp->lhsp());
        }
        return buildFixedSeqp(checks, nodep->fileline());
    }

    // IEEE 1800-2023 16.12.4-5, 16.12.7 and 16.14.8. A sequence is
    // nonvacuous even when the other arm succeeds by antecedent mismatch.
    // Test the implication on the common fixed endpoint. Keep earlier tests
    // of the AND arm so they can fail on their own clock.
    AstNodeExpr* fixedCompoundPropertyp(AstNodeExpr* nodep) {
        const bool disjunction = VN_IS(nodep, SOr);
        if (!disjunction && !VN_IS(nodep, SAnd)) return nullptr;
        AstNodeBiop* const opp = VN_AS(nodep, NodeBiop);
        AstNodeExpr* seqp = opp->lhsp();
        AstImplication* implp = VN_CAST(opp->rhsp(), Implication);
        if (!implp) {
            seqp = opp->rhsp();
            implp = VN_CAST(opp->lhsp(), Implication);
        }
        if (!implp || !implp->isOverlapped() || implp->isFollowedBy()
            || !isPlainBoolean(implp->rhsp())) {
            return nullptr;
        }
        // Match items and nested properties need their own per-attempt evaluation.
        if (nodep->exists([](const AstExprStmt*) { return true; })
            || seqp->exists([](const AstImplication*) { return true; })
            || implp->lhsp()->exists([](const AstImplication*) { return true; })) {
            return nullptr;
        }
        const int length = fixedLength(seqp);
        if (length < 0 || (disjunction && length) || length != fixedLength(implp->lhsp())) {
            return nullptr;
        }
        FixedChecks checks;
        std::vector<FixedGuard> guards;
        if (!flattenFixedSeq(seqp, 0, checks, &guards)) return nullptr;
        for (const FixedGuard& guard : guards) {
            // Merge guard and leaf rejection at the same step. Leave sparse guarded
            // delays to the NFA; expanding them into individual steps would be costly.
            int tick = guard.end - guard.length;
            for (auto it = checks.lower_bound(tick);; ++it, ++tick) {
                if (it == checks.end() || it->first != tick) return nullptr;
                it->second.push_back(guard.condp);
                if (tick == guard.end) break;
            }
        }
        AstNodeExpr* const matchp = fixedEndMatchp(implp->lhsp(), length);
        if (!matchp) return nullptr;
        FileLine* const flp = nodep->fileline();
        AstNodeExpr* const conditionp
            = new AstLogOr{flp, new AstLogNot{flp, matchp}, implp->rhsp()->cloneTreePure(false)};
        if (disjunction) return new AstLogOr{flp, buildFixedSeqp(checks, flp), conditionp};
        checks[length].push_back(conditionp);
        AstNodeExpr* const resultp = buildFixedSeqp(checks, flp);
        conditionp->deleteTree();
        return resultp;
    }

    // A retiring terminal window accepts each start once. A fixed linear chain can
    // also count each rejection independently for a negated property. For a guard
    // such as throughout, one attempt can fail its guard and a required step together.
    bool countLinearAttempts(AstNodeExpr* seqp, bool negated) const {
        unsigned ranges = 0;
        bool linear = true;
        seqp->foreach([&](AstNodeExpr* nodep) {
            if (AstSExpr* const sexprp = VN_CAST(nodep, SExpr)) {
                const AstDelay* const delayp = VN_CAST(sexprp->delayp(), Delay);
                if (delayp && delayp->isRangeDelay()) ++ranges;
            } else if (nodep->isMultiCycleSva() && (negated || !VN_IS(nodep, SThroughout))) {
                linear = false;
            }
        });
        return linear && ((m_retiringRange && ranges == 1) || (negated && ranges == 0));
    }

    // Such an antecedent has at most one endpoint per start and one start per endpoint.
    static bool singleEndpointPerClock(AstNodeExpr* seqp) {
        return fixedLength(seqp) >= 0 && !seqp->exists([](const AstNodeExpr* nodep) {
            return nodep->isMultiCycleSva() && !VN_IS(nodep, SExpr);
        });
    }

    // Reset scope between antecedent and consequent: liveness must not leak.
    // m_outerAbortStack survives: an abort wrapping the implication covers the
    // consequent too (IEEE 1800-2023 16.12.14).
    void resetScope() {
        m_inUnboundedScope = false;
        m_temporalGuardStack.clear();
    }

    BuildResult buildExpr(AstNodeExpr* nodep, SvaStateVertex* entryVtxp,
                          bool isTopLevelStep = false) {
        VL_RESTORER(m_wantBoolLeaf);
        const bool wantBoolLeaf = m_wantBoolLeaf;
        m_wantBoolLeaf = false;
        if (AstSExpr* const sexprp = VN_CAST(nodep, SExpr)) {
            return buildSExpr(sexprp, entryVtxp, isTopLevelStep, wantBoolLeaf);
        }
        if (AstSConsRep* const repp = VN_CAST(nodep, SConsRep)) {
            return buildConsRep(repp, entryVtxp, isTopLevelStep);
        }
        if (AstPropAlways* const alwaysp = VN_CAST(nodep, PropAlways)) {
            return buildPropAlways(alwaysp, entryVtxp, isTopLevelStep);
        }
        if (AstSGotoRep* const repp = VN_CAST(nodep, SGotoRep)) {
            return buildGotoRep(repp, entryVtxp);
        }
        // A one-tick Boolean combination has one endpoint, including when a
        // cover or antecedent consumes it. Keep the condition on its start.
        if ((VN_IS(nodep, SAnd) || VN_IS(nodep, SOr)) && isBooleanSequence(nodep)) {
            return {entryVtxp, cloneBoolean(nodep), {}};
        }
        if (nodep == m_graph.m_choice.propp) {
            AstSThroughout* const throughp = VN_CAST(nodep, SThroughout);
            if (SvaStateVertex* const endp
                = terminalChoice(throughp ? throughp->rhsp() : nodep, entryVtxp)) {
                return {endp, nullptr, {}};
            }
        }
        if (AstSThroughout* const throughoutp = VN_CAST(nodep, SThroughout)) {
            return buildThroughout(throughoutp, entryVtxp, isTopLevelStep, wantBoolLeaf);
        }
        if (AstSOr* const orp = VN_CAST(nodep, SOr)) {
            return buildOrMerge(orp->lhsp(), orp->rhsp(), entryVtxp, orp->fileline(),
                                wantBoolLeaf);
        }
        if (AstLogOr* const orp = VN_CAST(nodep, LogOr)) {
            return buildOrMerge(orp->lhsp(), orp->rhsp(), entryVtxp, orp->fileline(),
                                wantBoolLeaf);
        }
        if (AstSAnd* const andp = VN_CAST(nodep, SAnd)) {
            return buildAndCombiner(andp->lhsp(), andp->rhsp(), entryVtxp, andp->fileline(),
                                    wantBoolLeaf);
        }
        if (AstSIntersect* const intp = VN_CAST(nodep, SIntersect)) {
            // IEEE 1800-2023 16.9.6: both operands match over one window with
            // equal start and end (equal length). Lower to a single sequence
            // that conjoins both operands' per-cycle checks -- correct under
            // concurrent attempts, where the done-latch combiner conflates the
            // two operands' start times and over-accepts. The combiner remains
            // only as a fallback for operands that do not flatten.
            const int lhsLen = fixedLength(intp->lhsp());
            const int rhsLen = fixedLength(intp->rhsp());
            if (lhsLen >= 0 && rhsLen >= 0) {
                if (lhsLen != rhsLen) {
                    // Unequal fixed lengths share no common length -> never matches.
                    return buildNeverMatchIntersect(intp, entryVtxp, isTopLevelStep,
                                                    "intersect operands have no common length");
                }
                if (AstNodeExpr* const conjp
                    = conjoinFixedSeqs(intp->lhsp(), intp->rhsp(), intp->fileline())) {
                    return buildFromLoweringTree(conjp, entryVtxp, isTopLevelStep);
                }
                return buildAndCombiner(intp->lhsp(), intp->rhsp(), entryVtxp, intp->fileline(),
                                        wantBoolLeaf);
            }
            return buildVarLenIntersect(intp, entryVtxp, isTopLevelStep);
        }
        if (AstSWithin* const withinp = VN_CAST(nodep, SWithin)) {
            return buildSWithin(withinp, entryVtxp, isTopLevelStep);
        }
        if (AstAbortOn* const ap = VN_CAST(nodep, AbortOn)) {
            return buildAbortOn(ap->condp(), ap->propp(), entryVtxp, ap->kind(), ap->fileline(),
                                isTopLevelStep, wantBoolLeaf);
        }
        if (VN_IS(nodep, SNonConsRep)) return BuildResult::fail();
        if (AstImplication* const implp = VN_CAST(nodep, Implication)) {
            return buildImplicationEdges(implp->lhsp(), implp->rhsp(), entryVtxp,
                                         implp->isOverlapped(), implp->isFollowedBy(),
                                         implp->lhsp(), implp->fileline());
        }
        if (AstUntil* const untilp = VN_CAST(nodep, Until)) {
            return buildUntil(untilp, entryVtxp, isTopLevelStep);
        }
        // Boolean leaf (including LogAnd): return as finalCond
        return {entryVtxp, nodep, {}};
    }

    // Wire an implication / followed-by from `entryVtxp`: builds the antecedent,
    // emits the match-link (and for followed-by the reject-sink edge), inserts a
    // delay vertex for non-overlapped forms, and builds the body. Used both for
    // nested AstImplication in pexpr position and for the top-level assertion
    // antecedent -- `errorNodep` anchors the "unsupported sequence antecedent"
    // error, which differs between the two call sites.
    BuildResult buildImplicationEdges(AstNodeExpr* antExprp, AstNodeExpr* bodyExprp,
                                      SvaStateVertex* entryVtxp, bool isOverlapped,
                                      bool isFollowedBy, AstNode* errorNodep, FileLine* flp) {
        // Vertices are appended, so those after the current tail belong to the antecedent
        V3GraphVertex::List& vertices = m_graph.m_graph.vertices();
        const V3GraphVertex* const lastPrep = vertices.backp();
        // entryVtxp can be shared with other operands, so is not marked; instead the
        // guards the antecedent adds to it are removed again below
        std::vector<AstNodeExpr*>& entryConds = entryVtxp->m_guardps;
        const size_t entryCondsNum = entryConds.size();
        const BuildResult antResult = buildExpr(antExprp, entryVtxp);
        if (!antResult.valid()) return antResult;
        for (auto it = vertices.rbegin(); &*it != lastPrep; ++it)
            static_cast<SvaStateVertex*>(&*it)->m_isAntecedent = true;

        // Followed-by requires pure-boolean antecedent for non-vacuous-fail at
        // the attempt-start cycle. IEEE 1800-2023 16.12.9 permits a multi-cycle
        // sequence LHS, so this is an implementation gap rather than illegal SV.
        if (isFollowedBy && antResult.termVertexp != entryVtxp) {
            errorNodep->v3warn(E_UNSUPPORTED,
                               "Unsupported: sequence expression as antecedent of followed-by"
                               " (#-# / #=#) (IEEE 1800-2023 16.12.9)");
            return BuildResult::failWithError();
        }
        UASSERT_OBJ(!isFollowedBy || antResult.finalCondp, errorNodep,
                    "followed-by antecedent terminal at entry must carry finalCondp");

        // Use raw createStateVertex() so trigVtxp starts without liveness --
        // reaching the antecedent terminal is a definitive event.
        SvaStateVertex* const trigVtxp = m_graph.createStateVertex();
        AstNodeExpr* antMatchp = sampledClone(antResult.finalCondp);
        // finalCondp is cloned into the Sampled nodes; if the original is
        // not parented anywhere in the AST anymore it must be freed here
        // or ASan flags it as a leak (e.g. t_sequence_bool_ops).
        freeUnlinkedCondp(antResult.finalCondp);
        // Antecedent vertices do not reject on a dropped throughout guard, so a guard
        // dropped on the last tick must instead prevent the match
        if (AstNodeExpr* const guardp
            = sampledConjunction(flp, antResult.termVertexp->m_guardps,
                                 antResult.termVertexp == entryVtxp ? entryCondsNum : 0)) {
            antMatchp = antMatchp ? new AstLogAnd{flp, antMatchp, guardp} : guardp;
        }
        entryConds.resize(entryCondsNum);
        // Followed-by non-vacuous fail: rejectOnFail fires when the attempt
        // is live (termVtx reachable) and sampled(antecedent) is false.
        if (isFollowedBy) {
            SvaStateVertex* const sinkVtxp = m_graph.createStateVertex();
            sinkVtxp->m_isRejectSink = true;
            m_graph.addLink(antResult.termVertexp, sinkVtxp, antMatchp->cloneTreePure(false))
                ->m_rejectOnFail
                = true;
        }
        m_graph.addLink(antResult.termVertexp, trigVtxp, antMatchp);
        resetScope();

        SvaStateVertex* bodyEntryp = trigVtxp;
        if (!isOverlapped) {
            SvaStateVertex* const delayVtxp = m_graph.createStateVertex();
            m_graph.addClockedEdge(trigVtxp, delayVtxp);
            bodyEntryp = delayVtxp;
        }
        // An empty antecedent match must not start the consequent, but a zero-minimum
        // repetition's empty match is not handled here; keep the merge vertex for those
        VL_RESTORER(m_wantBoolLeaf);
        m_wantBoolLeaf = !hasZeroMinRep(antExprp);
        return buildExpr(bodyExprp, bodyEntryp, /*isTopLevelStep=*/true);
    }

    BuildResult build(AstNodeExpr* exprp) {
        m_graph.m_startVertexp = scopedCreateVertex();
        VL_RESTORER(m_wantBoolLeaf);
        m_wantBoolLeaf = true;
        return buildExpr(exprp, m_graph.m_startVertexp, /*isTopLevelStep=*/true);
    }
};

// A cover sequence directive counts its matches; a sequence event control does not
static bool countsMatches(const AstNodeCoverOrAssert* assertp) {
    const AstCover* const coverp = VN_CAST(assertp, Cover);
    return coverp && coverp->isCoverSeq() && !coverp->isSeqEvent();
}

//######################################################################
// NFA Lowering (converts NFA graph to synthesizable AstAlways blocks)

class SvaNfaLowering final {
    AstNodeModule* const m_modp;  // Module to add state vars and always blocks to
    AstNodeDType* const m_u32DTypep;  // Shared unsigned counter dtype
    V3UniqueNames m_names{"__Vnfa"};  // Unique names for generated variables
    size_t m_statDelayRingEdgeVisits = 0;  // Delay-ring incoming edges visited
    size_t m_statLinkEdgeVisits = 0;  // Incoming edges visited while resolving Links
    size_t m_statImpliedGuards = 0;  // Guard checks omitted as implied by the vertex state

    // State registers whose contents belong to an earlier scoped kill generation.
    std::unordered_map<AstVar*, AstVar*> m_scopedStateValidity;

    // Per-lowering shared context (passed to phase sub-functions)
    // Per-vertex lowering state is stored in SvaVertexData and accessed via
    // V3GraphVertex::userp() (see SvaStateVertex::datap()).
    struct LowerCtx final {
        FileLine* flp;  // Source location for generated AST
        AstSenTree* senTreep;  // Clock sensitivity tree
        AstNodeExpr* disableExprp;  // disable iff expression (may be nullptr)
        AstNodeExpr* matchCondp;  // Final boolean match condition (may be nullptr)
        VAssertType assertType;  // Assertion type for control tasks
        VAssertDirectiveType directiveType;  // Directive type for control tasks
        AstVar* scopedValidp;  // State belongs to the current scoped Kill generation
        AstVar* killVarp;  // Last observed global kill generation
        SvaGraph& graph;  // NFA graph
    };

    // Build a match-now expression: stateSig[i] && $sampled(condp)
    static AstNodeExpr* buildMatchNow(FileLine* flp, AstNodeExpr* stateExprp, AstNodeExpr* condp) {
        AstNodeExpr* const statep = stateExprp->cloneTreePure(false);
        if (!condp) return statep;
        return new AstLogAnd{flp, statep, sampledClone(condp)};
    }
    static AstNodeExpr* andCond(FileLine* flp, AstNodeExpr* exprp, AstNodeExpr* condp) {
        if (!condp) return exprp;
        return new AstLogAnd{flp, exprp, condp->cloneTreePure(false)};
    }
    // Guard lists are snapshots of the builder's guard scopes, so two lists share guards
    // only as a prefix. Return its length.
    static size_t commonGuardsNum(const std::vector<AstNodeExpr*>& aps,
                                  const std::vector<AstNodeExpr*>& bps) {
        return std::mismatch(aps.begin(), aps.end(), bps.begin(), bps.end()).first - aps.begin();
    }
    // Number of leading guards of guardps that the state of vtxp already implies
    size_t impliedGuardsNum(const SvaStateVertex* const vtxp,
                            const std::vector<AstNodeExpr*>& guardps) {
        const size_t num = commonGuardsNum(guardps, vtxp->datap()->impliedGuardps);
        m_statImpliedGuards += num;
        return num;
    }
    // bp is always non-null; only ap can be null (serving as accumulator).
    static AstNodeExpr* orExprs(FileLine* flp, AstNodeExpr* ap, AstNodeExpr* bp) {
        if (!ap) return bp;
        return new AstLogOr{flp, ap, bp};
    }
    static AstNodeExpr* addCountp(FileLine* const flp, AstNodeExpr* const totalCountp,
                                  AstNodeExpr* const contributionp,
                                  AstNodeExpr* const enablep = nullptr) {
        // contribution = enable ? contribution : 0;
        AstNodeExpr* const enabledContributionp
            = enablep ? new AstCond{flp, enablep, contributionp,
                                    newTypedConstp(flp, contributionp->dtypep(), 0)}
                      : contributionp;
        if (!totalCountp) return enabledContributionp;
        return new AstAdd{flp, totalCountp, enabledContributionp};
    }
    static AstNodeExpr* gateCheckedCountp(FileLine* const flp, AstNodeExpr* const countp,
                                          AstNodeExpr*& overflowp, AstNodeExpr* const enablep) {
        if (overflowp) {
            overflowp = new AstLogAnd{flp, enablep->cloneTreePure(false), overflowp};
        }
        return addCountp(flp, nullptr, countp, enablep);
    }
    static AstNodeExpr* addCheckedCountp(FileLine* const flp, AstNodeExpr* const totalCountp,
                                         AstNodeExpr* const contributionp, AstNodeExpr*& overflowp,
                                         AstNodeExpr* const contributionOverflowp = nullptr) {
        if (contributionOverflowp) { overflowp = orExprs(flp, overflowp, contributionOverflowp); }
        if (!totalCountp) return contributionp;
        AstNodeExpr* const oldTotalp = totalCountp->cloneTreePure(false);
        AstNodeExpr* const resultp = new AstAdd{flp, totalCountp, contributionp};
        overflowp
            = orExprs(flp, overflowp, new AstLt{flp, resultp->cloneTreePure(false), oldTotalp});
        return resultp;
    }
    AstIf* newCountOverflowWarning(FileLine* const flp, AstNodeExpr* const condp) const {
        AstDisplay* const dispp = new AstDisplay{
            flp, VDisplayType::DT_WARNING,
            "Cover sequence match count overflowed 32-bit storage; results may be incorrect.",
            nullptr, nullptr};
        dispp->fmtp()->timeunit(m_modp->timeunit());
        AstIf* const ifp = new AstIf{flp, condp, dispp};
        ifp->branchPred(VBranchPred::BP_UNLIKELY);
        return ifp;
    }
    static AstNodeExpr* killActive(LowerCtx& c) {
        return new AstNeq{c.flp, new AstVarRef{c.flp, c.killVarp, VAccess::READ},
                          assertKillGet(c.flp, c.assertType, c.directiveType)};
    }
    static AstNodeExpr* notKillActive(LowerCtx& c) { return new AstLogNot{c.flp, killActive(c)}; }
    static AstNodeExpr* gateNotKill(LowerCtx& c, AstNodeExpr* exprp) {
        if (!exprp) return nullptr;
        return new AstLogAnd{c.flp, exprp, notKillActive(c)};
    }
    static AstNodeExpr* nextRingIndex(FileLine* flp, AstNodeExpr* idxExprp, uint32_t size) {
        const auto u32Const = [flp](uint32_t value) {
            return new AstConst{flp, AstConst::WidthedValue{}, 32, value};
        };
        UASSERT_OBJ(size > 0, idxExprp, "Ring size must be positive");
        if (size == 1) {
            VL_DO_DANGLING(idxExprp->deleteTree(), idxExprp);
            return u32Const(0);
        }
        // idx == size - 1 ? 0 : idx + 1
        AstAdd* const addp = new AstAdd{flp, idxExprp->cloneTreePure(false), u32Const(1)};
        addp->dtypeFrom(idxExprp);
        AstCond* const condp
            = new AstCond{flp, new AstEq{flp, idxExprp, u32Const(size - 1)}, u32Const(0), addp};
        condp->dtypeFrom(idxExprp);
        return condp;
    }
    static AstNodeExpr* delayRingSlot(FileLine* flp, SvaStateVertex* vtxp, AstNodeExpr* idxExprp,
                                      VAccess access = VAccess::READ) {
        // ring[idx]
        AstVar* const ringp = vtxp->datap()->delayRingVarp;
        AstVarRef* const refp = new AstVarRef{flp, ringp, access};
        if (vtxp->datap()->delayRingCounts) return new AstArraySel{flp, refp, idxExprp};
        return new AstSel{flp, refp, idxExprp, 1};
    }
    static AstNodeExpr* delayRingHeadCount(FileLine* flp, SvaStateVertex* vtxp) {
        AstNodeExpr* const headp
            = new AstVarRef{flp, vtxp->datap()->delayRingHeadVarp, VAccess::READ};
        if (vtxp->datap()->delayRingCounts) return headp;
        return new AstExtend{flp, headp, vtxp->datap()->delayRingLiveCountVarp->dtypep()->width()};
    }
    static AstNodeExpr* delayRingAtLastIndex(FileLine* const flp, AstVar* const idxp,
                                             const uint32_t size) {
        return new AstEq{flp, new AstVarRef{flp, idxp, VAccess::READ},
                         new AstConst{flp, AstConst::WidthedValue{}, 32, size - 1}};
    }
    static AstNodeExpr* delayRingOutputCount(FileLine* const flp, SvaStateVertex* const vtxp) {
        AstVar* const idxp = vtxp->datap()->delayRingIdxVarp;
        const uint32_t size = vtxp->m_delayRingSize;
        AstNodeExpr* outgoingValidp
            = new AstVarRef{flp, vtxp->datap()->delayRingWrappedVarp, VAccess::READ};
        if (!vtxp->m_isFixedDelayRing) {
            outgoingValidp
                = new AstLogOr{flp, outgoingValidp, delayRingAtLastIndex(flp, idxp, size)};
        }
        AstVar* const liveCountVarp = vtxp->datap()->delayRingLiveCountVarp;
        return new AstCond{flp, outgoingValidp, delayRingHeadCount(flp, vtxp),
                           newTypedConstp(flp, liveCountVarp->dtypep(), 0)};
    }
    static AstNodeExpr* delayRingHasLiveThreadsp(FileLine* const flp,
                                                 AstVar* const liveCountVarp) {
        // active = live_count != 0;
        return new AstNeq{flp, new AstVarRef{flp, liveCountVarp, VAccess::READ},
                          newTypedConstp(flp, liveCountVarp->dtypep(), 0)};
    }

    std::unordered_map<VNRef<AstSenTree>, AstVar*> m_observedClocks;
    V3UniqueNames m_obsClockNames{"__VnfaObservedClock"};

    // Phase 3 output signals
    struct SignalSet final {
        AstNodeExpr* terminalActivep = nullptr;  // OR of all successful terminal matches
        AstNodeExpr* matchCountp = nullptr;  // NFA paths completing the sequence this tick
        AstNodeExpr* matchCountOverflowp = nullptr;  // Match count overflow this tick
        AstNodeExpr* rejectBasep = nullptr;  // Reject when a terminal match fails
        AstNodeExpr* requiredStepRejectp = nullptr;  // Per-source reject from rejectOnFail Links
        AstNodeExpr* throughoutRejectp = nullptr;  // Reject when a throughout guard drops
        AstNodeExpr* threadFailCountp = nullptr;  // Number of threads rejected on this tick
    };

    // Disable condition also aborts attempts between clock events. A constant disable
    // never rises, and $sampled is unsupported in a sensitivity list.
    static bool isAsyncDisable(const AstNodeExpr* const disableExprp) {
        return disableExprp && !VN_IS(disableExprp, Const)
               && !disableExprp->exists([](const AstSampled*) { return true; });
    }

    // Emit the clocked update block of registers that hold pending attempts. The clearp
    // statements reset the same registers: a disable rising between clock events also
    // aborts pending attempts (IEEE 1800-2023 16.12), so clearp runs on that rising edge
    // in a separate block. It must clear unconditionally, as the disable may already be
    // false again when it runs, and the update block must not run on that edge, as it
    // would advance the attempts as if the clock had ticked. Blocks that hold no attempt
    // state, such as the $assertkill acknowledge in emitKillAckNba, do not go through here.
    // Scoped Kill also uses the clear list for any state that retains its value across edges.
    void addStateAlways(LowerCtx& c, AstNodeStmt* bodyp, AstNodeStmt* clearp) {
        if (c.scopedValidp) {
            UASSERT_OBJ(clearp, bodyp, "Scoped assertion state needs reset assignments");
            for (AstNodeStmt* const stmtp : VNList<AstNodeStmt>{clearp}) {
                AstVar* const varp = VN_AS(VN_AS(stmtp, AssignDly)->lhsp(), VarRef)->varp();
                m_scopedStateValidity.emplace(varp, c.scopedValidp);
            }
            // Clear fields that could otherwise retain stale values when the update is
            // conditional.
            AstNodeStmt* const resetp = new AstIf{
                c.flp, new AstLogNot{c.flp, new AstVarRef{c.flp, c.scopedValidp, VAccess::READ}},
                isAsyncDisable(c.disableExprp) ? clearp->cloneTree(true) : clearp};
            if (!isAsyncDisable(c.disableExprp)) clearp = nullptr;
            resetp->addNext(bodyp);
            bodyp = resetp;
        }
        m_modp->addStmtsp(
            newAssertAlways(c.flp, VAlwaysKwd::ALWAYS, c.senTreep->cloneTree(false), bodyp));
        if (!clearp) return;
        m_modp->addStmtsp(newAssertAlways(
            c.flp, VAlwaysKwd::ALWAYS,
            new AstSenTree{c.flp, new AstSenItem{c.flp, VEdgeType::ET_POSEDGE,
                                                 c.disableExprp->cloneTreePure(false)}},
            clearp));
    }

    // Boolean edge contribution to a state register or packed ring: src && cond && !disable
    static AstNodeExpr* gatedEdgeSigp(LowerCtx& c, const SvaTransEdge& tedger) {
        const SvaStateVertex* const fromVtxp = tedger.fromVtxp();
        UASSERT_OBJ(fromVtxp->datap()->stateSigp, fromVtxp, "Edge source missing stateSig");
        AstNodeExpr* const srcSigp
            = andCond(c.flp, fromVtxp->datap()->stateSigp->cloneTreePure(false), tedger.m_condp);
        if (!c.disableExprp) return srcSigp;
        return new AstLogAnd{c.flp, srcSigp,
                             new AstLogNot{c.flp, c.disableExprp->cloneTreePure(false)}};
    }

    // Phase 2/2b/2c: Emit NBA register updates and in-place delay-ring writes.
    // Phase 2: State register NBA always block. Each clocked-edge target
    // latches the OR of its incoming contributions.
    void emitStateRegisterNba(LowerCtx& c) {
        const bool needsClear = c.scopedValidp || isAsyncDisable(c.disableExprp);
        AstNodeStmt* bodyp = nullptr;
        AstNodeStmt* clearp = nullptr;
        for (const V3GraphVertex& vtxr : c.graph.m_graph.vertices()) {
            const SvaStateVertex* const vtxp = static_cast<const SvaStateVertex*>(&vtxr);
            if (!vtxp->datap()->stateVarp) continue;

            AstNodeExpr* nextStatep = nullptr;
            for (const V3GraphEdge& edger : vtxp->inEdges()) {
                const SvaTransEdge& tedger = static_cast<const SvaTransEdge&>(edger);
                if (!tedger.m_consumesCycle) continue;
                nextStatep = orExprs(c.flp, nextStatep, gatedEdgeSigp(c, tedger));
            }

            UASSERT_OBJ(nextStatep, vtxp,
                        "Registered vertex has no clocked incoming contribution");
            nextStatep = gateNotKill(c, nextStatep);

            AstAssignDly* const assignp = new AstAssignDly{
                c.flp, new AstVarRef{c.flp, vtxp->datap()->stateVarp, VAccess::WRITE}, nextStatep};
            bodyp = AstNode::addNextNull(bodyp, assignp);
            if (needsClear) {
                clearp = AstNode::addNextNull(
                    clearp,
                    new AstAssignDly{
                        c.flp, new AstVarRef{c.flp, vtxp->datap()->stateVarp, VAccess::WRITE},
                        new AstConst{c.flp, AstConst::BitFalse{}}});
            }
        }
        if (bodyp) addStateAlways(c, bodyp, clearp);
    }

    // Phase 2b: In-place ring storage and registered ring metadata.
    void emitDelayRingUpdates(LowerCtx& c) {
        const bool needsClear = c.scopedValidp || isAsyncDisable(c.disableExprp);
        for (V3GraphVertex& vtxr : c.graph.m_graph.vertices()) {
            SvaStateVertex* const vtxp = static_cast<SvaStateVertex*>(&vtxr);
            if (!vtxp->datap()->delayRingVarp) continue;
            AstVar* const idxp = vtxp->datap()->delayRingIdxVarp;
            AstVar* const liveCountVarp = vtxp->datap()->delayRingLiveCountVarp;
            AstVar* const wrappedp = vtxp->datap()->delayRingWrappedVarp;
            const uint32_t size = static_cast<uint32_t>(vtxp->m_delayRingSize);
            const bool storesCounts = vtxp->datap()->delayRingCounts;

            // Packed rings store whether any thread arrives, count rings store how many.
            AstNodeExpr* incomingp = nullptr;
            AstNodeExpr* incomingOverflowp = nullptr;
            for (const V3GraphEdge& edger : vtxp->inEdges()) {
                ++m_statDelayRingEdgeVisits;
                const SvaTransEdge& tedger = static_cast<const SvaTransEdge&>(edger);
                UASSERT_OBJ(tedger.m_consumesCycle == vtxp->m_isFixedDelayRing, vtxp,
                            "Delay-ring incoming edge kind mismatch");
                if (!storesCounts) {
                    incomingp = orExprs(c.flp, incomingp, gatedEdgeSigp(c, tedger));
                    continue;
                }
                const SvaStateVertex* const fromVtxp = tedger.fromVtxp();
                UASSERT_OBJ(fromVtxp->datap()->stateCountSigp, fromVtxp,
                            "Delay-ring incoming source missing stateCountSig");
                // IEEE 1800-2023 16.14.1/16.14.3: assertion alternatives belong to one
                // evaluation; only cover sequence counts each end-of-match.
                AstNodeExpr* contribp = fromVtxp->datap()->stateCountSigp->cloneTreePure(false);
                AstNodeExpr* contribOverflowp
                    = fromVtxp->datap()->stateCountOverflowSigp
                          ? fromVtxp->datap()->stateCountOverflowSigp->cloneTreePure(false)
                          : nullptr;
                if (tedger.m_condp) {
                    contribp = gateCheckedCountp(c.flp, contribp, contribOverflowp,
                                                 tedger.m_condp->cloneTreePure(false));
                }
                if (c.disableExprp) {
                    contribp = gateCheckedCountp(
                        c.flp, contribp, contribOverflowp,
                        new AstLogNot{c.flp, c.disableExprp->cloneTreePure(false)});
                }
                incomingp = addCheckedCountp(c.flp, incomingp, contribp, incomingOverflowp,
                                             contribOverflowp);
            }
            UASSERT_OBJ(incomingp, vtxp, "Delay ring has no incoming edge");
            AstNodeExpr* const incomingCountp
                = storesCounts ? incomingp->cloneTreePure(false)
                               : new AstExtend{c.flp, incomingp->cloneTreePure(false),
                                               m_u32DTypep->width()};
            // Only this block accesses the storage. Other processes read the cached head, so
            // the ring can be updated in place without an NBA shadow copy.
            AstAssign* const writeIncomingp = new AstAssign{
                c.flp,
                delayRingSlot(c.flp, vtxp, new AstVarRef{c.flp, idxp, VAccess::READ},
                              VAccess::WRITE),
                incomingp};
            AstNodeStmt* updateBodyp = writeIncomingp;
            // live_count <= live_count - outgoing_count + incoming_count;
            AstNodeExpr* const outgoingp = delayRingOutputCount(c.flp, vtxp);
            AstNodeExpr* const afterOutgoingp
                = new AstSub{c.flp, new AstVarRef{c.flp, liveCountVarp, VAccess::READ}, outgoingp};
            AstNodeExpr* const oldAfterOutgoingp = afterOutgoingp->cloneTreePure(false);
            AstAdd* const nextLiveCountp = new AstAdd{c.flp, afterOutgoingp, incomingCountp};
            if (storesCounts) {
                AstNodeExpr* const liveOverflowp
                    = new AstLt{c.flp, nextLiveCountp->cloneTreePure(false), oldAfterOutgoingp};
                AstNodeExpr* const overflowp = orExprs(c.flp, incomingOverflowp, liveOverflowp);
                updateBodyp = newCountOverflowWarning(c.flp, overflowp);
                updateBodyp->addNext(writeIncomingp);
            } else {
                VL_DO_DANGLING(oldAfterOutgoingp->deleteTree(), oldAfterOutgoingp);
            }
            // Cache the outgoing slot for the next index after the write. Reading after
            // writing also handles one-slot rings and two-slot range rings without alias cases.
            AstNodeExpr* nextHeadIdxp
                = nextRingIndex(c.flp, new AstVarRef{c.flp, idxp, VAccess::READ}, size);
            if (!vtxp->m_isFixedDelayRing) {
                nextHeadIdxp = nextRingIndex(c.flp, nextHeadIdxp, size);
            }
            updateBodyp->addNext(new AstAssignDly{
                c.flp, new AstVarRef{c.flp, vtxp->datap()->delayRingHeadVarp, VAccess::WRITE},
                delayRingSlot(c.flp, vtxp, nextHeadIdxp)});
            updateBodyp->addNext(new AstAssignDly{
                c.flp, new AstVarRef{c.flp, liveCountVarp, VAccess::WRITE}, nextLiveCountp});
            // wrapped <= wrapped || idx == size - 1;
            updateBodyp->addNext(
                new AstAssignDly{c.flp, new AstVarRef{c.flp, wrappedp, VAccess::WRITE},
                                 new AstLogOr{c.flp, new AstVarRef{c.flp, wrappedp, VAccess::READ},
                                              delayRingAtLastIndex(c.flp, idxp, size)}});
            // idx <= next_idx;
            updateBodyp->addNext(new AstAssignDly{
                c.flp, new AstVarRef{c.flp, idxp, VAccess::WRITE},
                nextRingIndex(c.flp, new AstVarRef{c.flp, idxp, VAccess::READ}, size)});
            if (vtxp->m_delayRingAdvanceCondp) {
                updateBodyp
                    = new AstIf{c.flp, sampledClone(vtxp->m_delayRingAdvanceCondp), updateBodyp};
            }

            AstNodeExpr* clearCondp = killActive(c);
            if (vtxp->m_delayRingClearCondp) {
                clearCondp = orExprs(c.flp, clearCondp, sampledClone(vtxp->m_delayRingClearCondp));
            }
            if (vtxp->m_abortClearp) {
                clearCondp = orExprs(c.flp, clearCondp, sampledClone(vtxp->m_abortClearp));
            }
            if (c.disableExprp) {
                clearCondp = orExprs(c.flp, clearCondp, c.disableExprp->cloneTreePure(false));
            }
            AstNodeExpr* const guardp = sampledConjunction(c.flp, vtxp->m_guardps);
            if (guardp) clearCondp = orExprs(c.flp, clearCondp, new AstLogNot{c.flp, guardp});
            // Logically clear the ring without touching its wide storage.
            AstAssignDly* const clearCountp
                = new AstAssignDly{c.flp, new AstVarRef{c.flp, liveCountVarp, VAccess::WRITE},
                                   newTypedConstp(c.flp, liveCountVarp->dtypep(), 0)};
            clearCountp->addNext(new AstAssignDly{c.flp,
                                                  new AstVarRef{c.flp, wrappedp, VAccess::WRITE},
                                                  new AstConst{c.flp, AstConst::BitFalse{}}});
            clearCountp->addNext(new AstAssignDly{c.flp,
                                                  new AstVarRef{c.flp, idxp, VAccess::WRITE},
                                                  newTypedConstp(c.flp, idxp->dtypep(), 0)});
            // A one-slot range consumes its cached head on the very next tick, before
            // any new write has filled the cache after this reset.
            if (!vtxp->m_isFixedDelayRing && size == 1) {
                AstVar* const headp = vtxp->datap()->delayRingHeadVarp;
                clearCountp->addNext(new AstAssignDly{c.flp,
                                                      new AstVarRef{c.flp, headp, VAccess::WRITE},
                                                      newTypedConstp(c.flp, headp->dtypep(), 0)});
            }
            updateBodyp = new AstIf{c.flp, clearCondp, clearCountp, updateBodyp};

            addStateAlways(c, updateBodyp, needsClear ? clearCountp->cloneTree(true) : nullptr);
        }
    }

    // Phase 2c: SAnd combiner done-latch always block.
    // NBA semantics ensure doneL/doneR read pre-update values (IEEE 16.9.5).
    void emitAndCombinerDoneLatchNba(LowerCtx& c) {
        const bool needsClear = c.scopedValidp || isAsyncDisable(c.disableExprp);
        for (const V3GraphVertex& vtxr : c.graph.m_graph.vertices()) {
            const SvaStateVertex* const avp = static_cast<const SvaStateVertex*>(&vtxr);
            if (!avp->datap()->doneLVarp) continue;
            // doneLVars is non-null only for AndCombiner vertices, which always
            // have both m_andLhsTermp and m_andRhsTermp set at build time.
            UASSERT_OBJ(avp->m_andLhsTermp && avp->m_andRhsTermp, avp,
                        "AndCombiner vertex missing LHS/RHS terminal");
            const SvaStateVertex* const lhsTermp = avp->m_andLhsTermp;
            const SvaStateVertex* const rhsTermp = avp->m_andRhsTermp;
            AstAssignDly* const clearLp = new AstAssignDly{
                c.flp, new AstVarRef{c.flp, avp->datap()->doneLVarp, VAccess::WRITE},
                new AstConst{c.flp, AstConst::BitFalse{}}};
            AstAssignDly* const clearRp = new AstAssignDly{
                c.flp, new AstVarRef{c.flp, avp->datap()->doneRVarp, VAccess::WRITE},
                new AstConst{c.flp, AstConst::BitFalse{}}};
            clearLp->addNext(clearRp);

            AstNodeExpr* const matchLNowp
                = buildMatchNow(c.flp, lhsTermp->datap()->stateSigp, avp->m_andLhsCondp);
            AstNodeExpr* const matchRNowp
                = buildMatchNow(c.flp, rhsTermp->datap()->stateSigp, avp->m_andRhsCondp);
            AstNodeExpr* gateLp = matchLNowp;
            AstNodeExpr* gateRp = matchRNowp;
            if (c.disableExprp) {
                AstNodeExpr* const notDisLp
                    = new AstLogNot{c.flp, c.disableExprp->cloneTreePure(false)};
                gateLp = new AstLogAnd{c.flp, gateLp, notDisLp};
                AstNodeExpr* const notDisRp
                    = new AstLogNot{c.flp, c.disableExprp->cloneTreePure(false)};
                gateRp = new AstLogAnd{c.flp, gateRp, notDisRp};
            }
            AstAssignDly* const setLp = new AstAssignDly{
                c.flp, new AstVarRef{c.flp, avp->datap()->doneLVarp, VAccess::WRITE},
                new AstConst{c.flp, AstConst::BitTrue{}}};
            AstIf* const setLIfp = new AstIf{c.flp, gateLp, setLp, nullptr};
            AstAssignDly* const setRp = new AstAssignDly{
                c.flp, new AstVarRef{c.flp, avp->datap()->doneRVarp, VAccess::WRITE},
                new AstConst{c.flp, AstConst::BitTrue{}}};
            AstIf* const setRIfp = new AstIf{c.flp, gateRp, setRp, nullptr};
            setLIfp->addNext(setRIfp);

            AstNodeExpr* clearCondp = new AstLogOr{c.flp, killActive(c),
                                                   avp->datap()->stateSigp->cloneTreePure(false)};
            if (c.disableExprp) {
                clearCondp = orExprs(c.flp, clearCondp, c.disableExprp->cloneTreePure(false));
            }
            AstIf* const topp = new AstIf{c.flp, clearCondp, clearLp, setLIfp};
            addStateAlways(c, topp, needsClear ? clearLp->cloneTree(true) : nullptr);
        }
    }

    void emitKillAckNba(LowerCtx& c) {
        AstAssignDly* const ackp
            = new AstAssignDly{c.flp, new AstVarRef{c.flp, c.killVarp, VAccess::WRITE},
                               assertKillGet(c.flp, c.assertType, c.directiveType)};
        m_modp->addStmtsp(
            newAssertAlways(c.flp, VAlwaysKwd::ALWAYS, c.senTreep->cloneTree(false), ackp));
    }

    // Phase 3/3a/3b: Compute terminal match/reject signals, required-step reject,
    // throughout-drop reject; clean up intermediate state signals.
    // Phase 3: terminalActive and rejectBase from Links to matchVertex.
    // Keep an exact number of uncompleted starts. A fixed-age ring supplies the
    // one start reaching its deadline even when younger starts are also live.
    void computeGuardedChoice(LowerCtx& c, SignalSet& sigs, bool needMatchCount) {
        const auto& choice = c.graph.m_choice;
        FileLine* const flp = c.flp;
        AstNodeDType* const countDTypep = m_modp->findUInt64DType();
        const auto read = [&](AstVar* p) { return new AstVarRef{flp, p, VAccess::READ}; };
        const auto zero = [&]() { return newTypedConstp(flp, countDTypep, 0); };
        const auto asCount
            = [&](AstNodeExpr* p) { return new AstExtend{flp, p, countDTypep->width()}; };
        const auto temp = [&](const char* name) {
            AstVar* const p
                = new AstVar{flp, VVarType::MODULETEMP, m_names.get(name), countDTypep};
            p->lifetime(VLifetime::STATIC_EXPLICIT);
            m_modp->addStmtsp(p);
            return p;
        };
        const auto comb = [&](const char* name, AstNodeExpr* valuep) {
            AstVar* const p = temp(name);
            m_modp->addStmtsp(newAssertAlways(
                flp, VAlwaysKwd::ALWAYS_COMB, nullptr,
                new AstAssign{flp, new AstVarRef{flp, p, VAccess::WRITE}, valuep}));
            return p;
        };
        AstVar* const pendingp = temp("Pending");
        const auto entry
            = [&]() { return choice.entryp->datap()->stateSigp->cloneTreePure(false); };
        const auto eligible = [&]() -> AstNodeExpr* {
            if (!choice.requiredp) return entry();
            return new AstLogAnd{flp, entry(), sampledClone(choice.requiredp)};
        };
        const auto due = [&]() { return choice.duep->datap()->stateSigp->cloneTreePure(false); };
        AstVar* const activep
            = comb("Active", new AstAdd{flp, read(pendingp), asCount(eligible())});
        AstNodeExpr* const earlyp = sampledClone(choice.earlyp);
        AstNodeExpr* const latep
            = choice.latep ? static_cast<AstNodeExpr*>(
                                 asCount(new AstLogAnd{flp, due(), sampledClone(choice.latep)}))
                           : zero();
        AstNodeExpr* const matchp
            = choice.unbounded
                  ? static_cast<AstNodeExpr*>(new AstCond{flp, earlyp, read(activep), latep})
                  : new AstAdd{flp, asCount(new AstLogAnd{flp, eligible(), earlyp}), latep};
        AstVar* const successp = comb(
            "Passed", choice.guardp ? new AstCond{flp, sampledClone(choice.guardp), matchp, zero()}
                                    : matchp);
        AstNodeExpr* const missedp
            = choice.unbounded ? static_cast<AstNodeExpr*>(zero())
                               : asCount(new AstLogAnd{
                                     flp, due(), new AstLogNot{flp, sampledClone(choice.latep)}});
        AstVar* const failedp
            = comb("Failed", choice.guardp ? new AstCond{flp, sampledClone(choice.guardp), missedp,
                                                         read(activep)}
                                           : missedp);
        AstNodeExpr* nextp
            = new AstSub{flp, new AstSub{flp, read(activep), read(successp)}, read(failedp)};
        if (c.disableExprp)
            nextp = new AstCond{flp, c.disableExprp->cloneTreePure(false), zero(), nextp};
        nextp = new AstCond{flp, killActive(c), zero(), nextp};
        const auto assign = [&](AstNodeExpr* p) {
            return new AstAssignDly{flp, new AstVarRef{flp, pendingp, VAccess::WRITE}, p};
        };
        addStateAlways(c, assign(nextp),
                       c.scopedValidp || isAsyncDisable(c.disableExprp) ? assign(zero())
                                                                        : nullptr);
        sigs.terminalActivep = new AstNeq{flp, read(successp), zero()};
        AstNodeExpr* failuresp = read(failedp);
        if (choice.requiredp) {
            AstNodeExpr* const rejectedp
                = new AstLogAnd{flp, entry(), new AstLogNot{flp, sampledClone(choice.requiredp)}};
            failuresp = new AstAdd{flp, failuresp, asCount(rejectedp)};
        }
        sigs.throughoutRejectp = new AstNeq{flp, failuresp->cloneTreePure(false), zero()};
        sigs.threadFailCountp = failuresp;
        if (needMatchCount) sigs.matchCountp = read(successp);
    }

    // Builder only adds Links (non-clocked) to matchVertex via addLink in
    // wireMatchAndMidSources. For cover sequence, also count each end-of-match
    // so the action can be replayed without unrolling endpoints.
    void computeTerminalMatchAndReject(LowerCtx& c, SignalSet& sigs, const bool needMatchCount) {
        for (const SvaTransEdge* const tedgep : c.graph.allEdges()) {
            if (tedgep->toVtxp() != c.graph.m_matchVertexp) continue;
            SvaStateVertex* const fromVtxp = tedgep->fromVtxp();
            UASSERT_OBJ(fromVtxp->datap()->stateSigp, fromVtxp,
                        "Terminal-link source missing stateSig");

            AstNodeExpr* srcSigp = fromVtxp->datap()->stateSigp->cloneTreePure(false);
            srcSigp = andCond(c.flp, srcSigp, tedgep->m_condp);
            if (needMatchCount) {
                UASSERT_OBJ(fromVtxp->datap()->stateCountSigp, fromVtxp,
                            "Terminal-link source missing stateCountSig");
                AstNodeExpr* contributionp
                    = fromVtxp->datap()->stateCountSigp->cloneTreePure(false);
                AstNodeExpr* contributionOverflowp
                    = fromVtxp->datap()->stateCountOverflowSigp
                          ? fromVtxp->datap()->stateCountOverflowSigp->cloneTreePure(false)
                          : nullptr;
                if (tedgep->m_condp) {
                    contributionp = gateCheckedCountp(c.flp, contributionp, contributionOverflowp,
                                                      tedgep->m_condp->cloneTreePure(false));
                }
                sigs.matchCountp
                    = addCheckedCountp(c.flp, sigs.matchCountp, contributionp,
                                       sigs.matchCountOverflowp, contributionOverflowp);
            }

            if (fromVtxp->m_delayRingSize && !fromVtxp->m_isFixedDelayRing) {
                sigs.terminalActivep
                    = orExprs(c.flp, sigs.terminalActivep, srcSigp->cloneTreePure(false));
                // reject |= (wrapped || idx == size - 1) && head && final_condition;
                AstNodeExpr* expireContribp = delayRingOutputCount(c.flp, fromVtxp);
                expireContribp = andCond(c.flp, expireContribp, tedgep->m_condp);
                sigs.rejectBasep = orExprs(c.flp, sigs.rejectBasep, expireContribp);
                VL_DO_DANGLING(srcSigp->deleteTree(), srcSigp);
            } else if (fromVtxp->m_isUnbounded || fromVtxp->m_isAndCombiner) {
                sigs.terminalActivep = orExprs(c.flp, sigs.terminalActivep, srcSigp);
            } else {
                sigs.terminalActivep
                    = orExprs(c.flp, sigs.terminalActivep, srcSigp->cloneTreePure(false));
                sigs.rejectBasep = orExprs(c.flp, sigs.rejectBasep, srcSigp);
            }
        }
        // wireMatchAndMidSources always adds a Link from result.termVertexp
        // to m_matchVertexp, so the loop above always sets terminalActivep.
        UASSERT_OBJ(sigs.terminalActivep, c.graph.m_matchVertexp,
                    "No terminal edge to match vertex");
    }

    AstNodeExpr* newThroughoutThreadFailCountp(LowerCtx& c, AstVar* const delayRingLiveCountVarp,
                                               AstNodeExpr* const stateExprp,
                                               AstNodeExpr* const enablep) {
        AstNodeExpr* const activeThreadCountp
            = delayRingLiveCountVarp
                  ? static_cast<AstNodeExpr*>(
                        new AstVarRef{c.flp, delayRingLiveCountVarp, VAccess::READ})
                  : new AstExtend{c.flp, stateExprp->cloneTreePure(false), m_u32DTypep->width()};
        return addCountp(c.flp, nullptr, activeThreadCountp, enablep);
    }

    // Phase 3b: Throughout-drop and ring-wide abort rejection.
    void computeThroughoutReject(LowerCtx& c, SignalSet& sigs, const bool needThreadFailCount) {
        for (const V3GraphVertex& vtxr : c.graph.m_graph.vertices()) {
            const SvaStateVertex* const vtxp = static_cast<const SvaStateVertex*>(&vtxr);
            if (vtxp->m_isAndCombiner) continue;
            // An antecedent vertex does not reject on a dropped guard, and an active vertex
            // cannot have dropped a guard its state implies
            const std::vector<AstNodeExpr*>& guardps = vtxp->m_guardps;
            const size_t firstGuardIdx
                = vtxp->m_isAntecedent ? guardps.size() : impliedGuardsNum(vtxp, guardps);
            if (firstGuardIdx == guardps.size() && !vtxp->m_abortRejectp) continue;
            AstNodeExpr* stateExprp = nullptr;
            if (vtxp->datap()->stateVarp) {
                stateExprp = new AstVarRef{c.flp, vtxp->datap()->stateVarp, VAccess::READ};
            } else if (vtxp->datap()->delayRingVarp && vtxp->m_isFixedDelayRing) {
                stateExprp
                    = delayRingHasLiveThreadsp(c.flp, vtxp->datap()->delayRingLiveCountVarp);
            } else {
                UASSERT_OBJ(vtxp->datap()->stateSigp, vtxp,
                            "Throughout-conds vertex missing state representation");
                stateExprp = vtxp->datap()->stateSigp->cloneTreePure(false);
            }
            AstNodeExpr* guardp = sampledConjunction(c.flp, guardps, firstGuardIdx);
            if (vtxp->m_abortRejectp) {
                AstNodeExpr* const notAbortp
                    = new AstLogNot{c.flp, sampledClone(vtxp->m_abortRejectp)};
                guardp = guardp
                             ? static_cast<AstNodeExpr*>(new AstLogAnd{c.flp, guardp, notAbortp})
                             : notAbortp;
            }
            AstNodeExpr* rejectCondp = new AstLogNot{c.flp, guardp};
            if (vtxp->m_abortClearp) {
                // Any abort clears the ring. Accept aborts suppress a simultaneous guard failure;
                // reject aborts are restored below so they still force rejection.
                AstNodeExpr* const notAbortClearp
                    = new AstLogNot{c.flp, sampledClone(vtxp->m_abortClearp)};
                rejectCondp = new AstLogAnd{c.flp, rejectCondp, notAbortClearp};
                if (vtxp->m_abortRejectp) {
                    rejectCondp
                        = new AstLogOr{c.flp, rejectCondp, sampledClone(vtxp->m_abortRejectp)};
                }
            }
            if (needThreadFailCount) {
                AstNodeExpr* const contributionp
                    = newThroughoutThreadFailCountp(c, vtxp->datap()->delayRingLiveCountVarp,
                                                    stateExprp, rejectCondp->cloneTreePure(false));
                sigs.threadFailCountp = addCountp(c.flp, sigs.threadFailCountp, contributionp);
                if (vtxp->m_abortRejectp && vtxp->m_delayRingAdvanceCondp) {
                    // An advancing ring thread also occupies its same-tick match vertex in the
                    // unrolled NFA, so abort rejection must replay both fail actions.
                    AstNodeExpr* const abortAndAdvancep
                        = new AstLogAnd{c.flp, sampledClone(vtxp->m_abortRejectp),
                                        sampledClone(vtxp->m_delayRingAdvanceCondp)};
                    AstNodeExpr* const matchContributionp = newThroughoutThreadFailCountp(
                        c, vtxp->datap()->delayRingLiveCountVarp, stateExprp, abortAndAdvancep);
                    sigs.threadFailCountp
                        = addCountp(c.flp, sigs.threadFailCountp, matchContributionp);
                }
            }
            sigs.throughoutRejectp = orExprs(c.flp, sigs.throughoutRejectp,
                                             new AstLogAnd{c.flp, stateExprp, rejectCondp});
        }
    }

    SignalSet computeSignals(LowerCtx& c, const bool needThreadFailCount,
                             const bool needThroughoutThreadFailCount, const bool needMatchCount,
                             const bool countTerminalFail) {
        SignalSet sigs;

        if (c.graph.m_choice.entryp)
            computeGuardedChoice(c, sigs, needMatchCount);
        else
            computeTerminalMatchAndReject(c, sigs, needMatchCount);

        // Phase 3a: required-step rejection.
        // Builder only sets m_rejectOnFail on non-clocked Links with m_condp
        // or m_condVtxp, and the source always has a resolved stateSig.
        for (const SvaTransEdge* const tedgep : c.graph.allEdges()) {
            if (!tedgep->m_rejectOnFail) continue;
            const SvaStateVertex* const fromVtxp = tedgep->fromVtxp();
            UASSERT_OBJ(fromVtxp->datap()->stateSigp && (tedgep->m_condp || tedgep->m_condVtxp),
                        fromVtxp,
                        "rejectOnFail Link must have condp/condVtxp and source stateSig");
            AstNodeExpr* const srcSigp = fromVtxp->datap()->stateSigp->cloneTreePure(false);
            AstNodeExpr* condp = nullptr;
            if (tedgep->m_condVtxp) {
                UASSERT_OBJ(tedgep->m_condVtxp->datap()->stateSigp, tedgep->m_condVtxp,
                            "rejectOnFail condVtxp missing stateSig");
                condp = tedgep->m_condVtxp->datap()->stateSigp->cloneTreePure(false);
                if (tedgep->m_condp) {
                    condp = new AstLogOr{c.flp, condp, tedgep->m_condp->cloneTreePure(false)};
                }
            } else {
                condp = tedgep->m_condp->cloneTreePure(false);
            }
            AstNodeExpr* const notCondp = new AstLogNot{c.flp, condp};
            AstNodeExpr* const rawFailp = new AstLogAnd{c.flp, srcSigp, notCondp};
            if (needThreadFailCount) {
                // thread_fail_count += fail;
                sigs.threadFailCountp = addCountp(
                    c.flp, sigs.threadFailCountp,
                    new AstExtend{c.flp, rawFailp->cloneTreePure(false), m_u32DTypep->width()});
            }
            AstNodeExpr* const failp = gateNotKill(c, rawFailp);
            sigs.requiredStepRejectp = orExprs(c.flp, sigs.requiredStepRejectp, failp);
        }

        computeThroughoutReject(c, sigs, needThroughoutThreadFailCount);
        if (countTerminalFail && c.matchCondp && sigs.rejectBasep) {
            // A linear sequence with one starting attempt per tick has at most one
            // terminal expiration per tick. Earlier required steps may also reject.
            sigs.threadFailCountp = addCountp(
                c.flp, sigs.threadFailCountp,
                new AstExtend{c.flp, sigs.rejectBasep->cloneTreePure(false), m_u32DTypep->width()},
                new AstLogNot{c.flp, sampledClone(c.matchCondp)});
        }
        if (sigs.threadFailCountp) {
            sigs.threadFailCountp
                = addCountp(c.flp, nullptr, sigs.threadFailCountp, notKillActive(c));
        }
        if (sigs.matchCountp) {
            if (c.matchCondp) {
                sigs.matchCountp = gateCheckedCountp(
                    c.flp, sigs.matchCountp, sigs.matchCountOverflowp, sampledClone(c.matchCondp));
            }
            sigs.matchCountp = gateCheckedCountp(c.flp, sigs.matchCountp, sigs.matchCountOverflowp,
                                                 notKillActive(c));
        }
        sigs.terminalActivep = gateNotKill(c, sigs.terminalActivep);
        sigs.rejectBasep = gateNotKill(c, sigs.rejectBasep);
        sigs.throughoutRejectp = gateNotKill(c, sigs.throughoutRejectp);

        // Clean up intermediate state signals. These are orphan subtrees
        // (never linked into the enclosing AST); deleteTree() is immediate
        // which is what we want since stateSigp lifetime ends with this scope.
        for (V3GraphVertex& vtxr : c.graph.m_graph.vertices()) {
            SvaStateVertex* const vtxp = static_cast<SvaStateVertex*>(&vtxr);
            AstNodeExpr*& sigp = vtxp->datap()->stateSigp;
            if (sigp) VL_DO_DANGLING(sigp->deleteTree(), sigp);
            AstNodeExpr*& countp = vtxp->datap()->stateCountSigp;
            if (countp) VL_DO_DANGLING(countp->deleteTree(), countp);
            AstNodeExpr*& overflowp = vtxp->datap()->stateCountOverflowSigp;
            if (overflowp) VL_DO_DANGLING(overflowp->deleteTree(), overflowp);
        }
        // Disable iff gating (IEEE 1800-2023 16.12) on the current level value.
        if (c.disableExprp) {
            // AssertPre samples the property predicate, while disable iff uses its
            // current value in Observed (IEEE 1800-2023 16.12). A compiler temporary
            // keeps that value outside the sampling of the original property operands.
            AstVar* const disabledp
                = new AstVar{c.flp, VVarType::MODULETEMP, m_obsClockNames.get("Disabled"),
                             m_modp->findBitDType()};
            disabledp->lifetime(VLifetime::STATIC_EXPLICIT);
            m_modp->addStmtsp(disabledp);
            m_modp->addStmtsp(newAssertAlways(
                c.flp, VAlwaysKwd::ALWAYS_COMB, nullptr,
                new AstAssign{c.flp, new AstVarRef{c.flp, disabledp, VAccess::WRITE},
                              c.disableExprp->cloneTreePure(false)}));
            const auto enabledp = [&]() {
                return new AstLogNot{c.flp, new AstVarRef{c.flp, disabledp, VAccess::READ}};
            };
            // terminalActivep is always set, so gate it unconditionally.
            sigs.terminalActivep = new AstLogAnd{c.flp, sigs.terminalActivep, enabledp()};
            if (sigs.rejectBasep) {
                sigs.rejectBasep = new AstLogAnd{c.flp, sigs.rejectBasep, enabledp()};
            }
            if (sigs.throughoutRejectp) {
                sigs.throughoutRejectp = new AstLogAnd{c.flp, sigs.throughoutRejectp, enabledp()};
            }
            if (sigs.requiredStepRejectp) {
                sigs.requiredStepRejectp
                    = new AstLogAnd{c.flp, sigs.requiredStepRejectp, enabledp()};
            }
            if (sigs.threadFailCountp) {
                sigs.threadFailCountp
                    = addCountp(c.flp, nullptr, sigs.threadFailCountp, enabledp());
            }
            if (sigs.matchCountp) {
                sigs.matchCountp = gateCheckedCountp(c.flp, sigs.matchCountp,
                                                     sigs.matchCountOverflowp, enabledp());
            }
        }

        if (sigs.matchCountOverflowp) {
            m_modp->addStmtsp(
                newAssertAlways(c.flp, VAlwaysKwd::ALWAYS, c.senTreep->cloneTree(false),
                                newCountOverflowWarning(c.flp, sigs.matchCountOverflowp)));
            sigs.matchCountOverflowp = nullptr;
        }

        return sigs;
    }

    // Progress of resolveLinkState on one vertex
    enum class LinkVisit : uint8_t { UNVISITED, IN_PROGRESS, RESOLVED };

    // Build the state signal of a link-only or SAnd combiner vertex once, after every
    // vertex it reads. Start, register and delay-ring vertices are seeded beforehand, and
    // match and reject sinks get no state signal here, so the recursion stops at them.
    void resolveLinkState(LowerCtx& c, SvaStateVertex* const vtxp, std::vector<LinkVisit>& visits,
                          const bool countMatches) {
        LinkVisit& visit = visits[vtxp->color()];
        if (visit == LinkVisit::RESOLVED) return;
        UASSERT_OBJ(visit == LinkVisit::UNVISITED, vtxp,
                    "NFA loop through Links without a register or delay ring");
        visit = LinkVisit::IN_PROGRESS;
        if (vtxp->m_isAndCombiner) {
            SvaStateVertex* const lhsTermp = vtxp->m_andLhsTermp;
            SvaStateVertex* const rhsTermp = vtxp->m_andRhsTermp;
            // AndCombiner vertices always have both terminal pointers set.
            UASSERT_OBJ(lhsTermp && rhsTermp, vtxp, "AndCombiner vertex missing LHS/RHS terminal");
            resolveLinkState(c, lhsTermp, visits, countMatches);
            resolveLinkState(c, rhsTermp, visits, countMatches);
            UASSERT_OBJ(lhsTermp->datap()->stateSigp && rhsTermp->datap()->stateSigp, vtxp,
                        "AndCombiner operand terminal has no state signal");
            AstNodeExpr* const matchLp
                = buildMatchNow(c.flp, lhsTermp->datap()->stateSigp, vtxp->m_andLhsCondp);
            AstNodeExpr* const matchRp
                = buildMatchNow(c.flp, rhsTermp->datap()->stateSigp, vtxp->m_andRhsCondp);
            AstNodeExpr* const doneLOrp = new AstLogOr{
                c.flp, new AstVarRef{c.flp, vtxp->datap()->doneLVarp, VAccess::READ}, matchLp};
            AstNodeExpr* const doneROrp = new AstLogOr{
                c.flp, new AstVarRef{c.flp, vtxp->datap()->doneRVarp, VAccess::READ}, matchRp};
            // Both operands matched since the attempt started. The done latches are cleared
            // once this holds, so they are never both set and one operand matches now.
            vtxp->datap()->stateSigp = new AstLogAnd{c.flp, doneLOrp, doneROrp};
            vtxp->datap()->stateCountSigp = new AstExtend{
                c.flp, vtxp->datap()->stateSigp->cloneTreePure(false), m_u32DTypep->width()};
        } else if (vtxp != c.graph.m_startVertexp && !vtxp->datap()->stateVarp
                   && !vtxp->datap()->delayRingVarp && !vtxp->m_isMatch && !vtxp->m_isRejectSink) {
            // OR of the active sources of the incoming Links, each gated by its Link
            // condition, together with the summed thread count
            AstNodeExpr* nextStatep = nullptr;
            AstNodeExpr* nextStateCountp = nullptr;
            AstNodeExpr* nextStateCountOverflowp = nullptr;
            for (const V3GraphEdge& er : vtxp->inEdges()) {
                ++m_statLinkEdgeVisits;
                const SvaTransEdge& te = static_cast<const SvaTransEdge&>(er);
                SvaStateVertex* const fromVtxp = te.fromVtxp();
                resolveLinkState(c, fromVtxp, visits, countMatches);
                UASSERT_OBJ(fromVtxp->datap()->stateSigp && fromVtxp->datap()->stateCountSigp,
                            fromVtxp, "Link source missing state signal");
                // The vertex is active only in a tick where one of these Links fires, so the
                // guards scoping all of them hold
                std::vector<AstNodeExpr*>& impliedps = vtxp->datap()->impliedGuardps;
                if (!nextStatep) {
                    impliedps = te.m_guardps;
                } else {
                    impliedps.resize(commonGuardsNum(impliedps, te.m_guardps));
                }
                AstNodeExpr* const contributionp = andCond(
                    c.flp, fromVtxp->datap()->stateSigp->cloneTreePure(false), te.m_condp);
                nextStatep = orExprs(c.flp, nextStatep, contributionp);
                AstNodeExpr* countContributionp
                    = fromVtxp->datap()->stateCountSigp->cloneTreePure(false);
                AstNodeExpr* countContributionOverflowp
                    = countMatches && fromVtxp->datap()->stateCountOverflowSigp
                          ? fromVtxp->datap()->stateCountOverflowSigp->cloneTreePure(false)
                          : nullptr;
                if (te.m_condp) {
                    AstNodeExpr* const enablep = te.m_condp->cloneTreePure(false);
                    countContributionp = gateCheckedCountp(c.flp, countContributionp,
                                                           countContributionOverflowp, enablep);
                }
                nextStateCountp
                    = countMatches
                          ? addCheckedCountp(c.flp, nextStateCountp, countContributionp,
                                             nextStateCountOverflowp, countContributionOverflowp)
                          : addCountp(c.flp, nextStateCountp, countContributionp);
            }
            vtxp->datap()->stateSigp = nextStatep;
            vtxp->datap()->stateCountSigp = nextStateCountp;
            vtxp->datap()->stateCountOverflowSigp = nextStateCountOverflowp;
        }
        // Complete the outgoing edge conditions before any target reads them
        for (V3GraphEdge& edger : vtxp->outEdges()) {
            SvaTransEdge& te = static_cast<SvaTransEdge&>(edger);
            const size_t firstGuardIdx = impliedGuardsNum(vtxp, te.m_guardps);
            te.andCond(c.flp, sampledConjunction(c.flp, te.m_guardps, firstGuardIdx));
        }
        visit = LinkVisit::RESOLVED;
    }

    // Phase 1: Resolve combinational Links in dependency order.
    void resolveLinks(LowerCtx& c, AstNodeExpr* triggerExprp, const bool countMatches) {
        // datap() was freshly allocated in lower() -- all state signals start null.
        c.graph.m_startVertexp->datap()->stateSigp = triggerExprp->cloneTreePure(false);
        c.graph.m_startVertexp->datap()->stateCountSigp
            = new AstExtend{c.flp, triggerExprp->cloneTreePure(false), m_u32DTypep->width()};
        for (V3GraphVertex& vtxr : c.graph.m_graph.vertices()) {
            SvaStateVertex* const vtxp = static_cast<SvaStateVertex*>(&vtxr);
            if (vtxp->datap()->stateVarp) {
                vtxp->datap()->stateSigp
                    = new AstVarRef{c.flp, vtxp->datap()->stateVarp, VAccess::READ};
                vtxp->datap()->stateCountSigp = new AstExtend{
                    c.flp, new AstVarRef{c.flp, vtxp->datap()->stateVarp, VAccess::READ},
                    m_u32DTypep->width()};
            } else if (vtxp->datap()->delayRingVarp) {
                if (vtxp->m_isFixedDelayRing) {
                    // state_count = wrapped ? head : 0; state = state_count != 0;
                    AstNodeExpr* const countp = delayRingOutputCount(c.flp, vtxp);
                    vtxp->datap()->stateSigp = new AstNeq{c.flp, countp->cloneTreePure(false),
                                                          newTypedConstp(c.flp, m_u32DTypep, 0)};
                    vtxp->datap()->stateCountSigp = countp;
                } else {
                    vtxp->datap()->stateSigp
                        = delayRingHasLiveThreadsp(c.flp, vtxp->datap()->delayRingLiveCountVarp);
                    vtxp->datap()->stateCountSigp = new AstVarRef{
                        c.flp, vtxp->datap()->delayRingLiveCountVarp, VAccess::READ};
                }
            }
        }
        // Indexed by the vertex colors numbered in lower()
        std::vector<LinkVisit> visits(c.graph.m_graph.vertices().size(), LinkVisit::UNVISITED);
        for (V3GraphVertex& vtxr : c.graph.m_graph.vertices()) {
            resolveLinkState(c, static_cast<SvaStateVertex*>(&vtxr), visits, countMatches);
        }
    }

public:
    // A disable iff uses the current value after clock-edge NBA updates (IEEE 1800-2023
    // 16.12). Advance the NFA and evaluate its directive together, retaining the existing
    // sampled operands, old-state reads and asynchronous cancellation between clock events.
    // Consume the original sensitivity and return an owned sensitivity on the observed tick.
    AstSenTree* observedClockp(AstSenTree* senTreep) {
        FileLine* const flp = senTreep->fileline();
        const auto it = m_observedClocks.find(*senTreep);
        AstVar* tickp;
        if (it == m_observedClocks.end()) {
            tickp = new AstVar{flp, VVarType::MODULETEMP, m_obsClockNames.get(""),
                               m_modp->findBitDType()};
            tickp->lifetime(VLifetime::STATIC_EXPLICIT);
            m_modp->addStmtsp(tickp);
            m_observedClocks.emplace(*senTreep, tickp);
            AstAssign* const togglep
                = new AstAssign{flp, new AstVarRef{flp, tickp, VAccess::WRITE},
                                new AstNot{flp, new AstVarRef{flp, tickp, VAccess::READ}}};
            m_modp->addStmtsp(new AstAlwaysObserved{flp, senTreep, togglep});
        } else {
            tickp = it->second;
            VL_DO_DANGLING(senTreep->deleteTree(), senTreep);
        }
        return new AstSenTree{flp, new AstSenItem{flp, VEdgeType::ET_BOTHEDGE,
                                                  new AstVarRef{flp, tickp, VAccess::READ}}};
    }
    // Combine terminal/reject signals into final output expression.
    static AstNodeExpr* assembleResult(AstNodeCoverOrAssert* const assertp, const bool negated,
                                       AstNodeExpr* const matchCondp, const SignalSet& sigs,
                                       AstNodeExpr** const outMatchpp) {
        FileLine* const flp = assertp->fileline();
        const bool isCover = VN_IS(assertp, Cover);
        AstNodeExpr* const terminalActivep = sigs.terminalActivep;
        AstNodeExpr* const rejectBasep = sigs.rejectBasep;
        AstNodeExpr* const throughoutRejectp = sigs.throughoutRejectp;
        AstNodeExpr* const requiredStepRejectp = sigs.requiredStepRejectp;
        // Property negation (IEEE 1800-2023 16.12.1 `not`): invert match/reject.
        if (negated) {
            if (isCover) {
                if (terminalActivep)
                    VL_DO_DANGLING(terminalActivep->deleteTree(), terminalActivep);
                AstNodeExpr* negRejectp = nullptr;
                if (matchCondp && rejectBasep) {
                    negRejectp = new AstLogAnd{flp, rejectBasep,
                                               new AstLogNot{flp, sampledClone(matchCondp)}};
                } else if (rejectBasep) {
                    VL_DO_DANGLING(rejectBasep->deleteTree(), rejectBasep);
                }
                if (throughoutRejectp) negRejectp = orExprs(flp, negRejectp, throughoutRejectp);
                if (requiredStepRejectp)
                    negRejectp = orExprs(flp, negRejectp, requiredStepRejectp);
                return negRejectp ? negRejectp : new AstConst{flp, AstConst::BitFalse{}};
            }
            // Negated assert/assume: output = !match.
            AstNodeExpr* matchp = terminalActivep;
            if (matchCondp) matchp = new AstLogAnd{flp, matchp, sampledClone(matchCondp)};
            if (outMatchpp) {
                AstNodeExpr* notPMatchp = nullptr;
                if (matchCondp && rejectBasep) {
                    notPMatchp = new AstLogAnd{flp, rejectBasep->cloneTreePure(false),
                                               new AstLogNot{flp, sampledClone(matchCondp)}};
                } else if (rejectBasep) {
                    notPMatchp = rejectBasep->cloneTreePure(false);
                }
                if (throughoutRejectp)
                    notPMatchp = orExprs(flp, notPMatchp, throughoutRejectp->cloneTreePure(false));
                if (requiredStepRejectp)
                    notPMatchp
                        = orExprs(flp, notPMatchp, requiredStepRejectp->cloneTreePure(false));
                *outMatchpp = notPMatchp;
            }
            if (throughoutRejectp)
                VL_DO_DANGLING(throughoutRejectp->deleteTree(), throughoutRejectp);
            if (rejectBasep) VL_DO_DANGLING(rejectBasep->deleteTree(), rejectBasep);
            if (requiredStepRejectp)
                VL_DO_DANGLING(requiredStepRejectp->deleteTree(), requiredStepRejectp);
            AstNodeExpr* const resultExprp = new AstLogNot{flp, matchp};
            return resultExprp;
        }
        if (isCover) {
            if (throughoutRejectp)
                VL_DO_DANGLING(throughoutRejectp->deleteTree(), throughoutRejectp);
            if (rejectBasep) VL_DO_DANGLING(rejectBasep->deleteTree(), rejectBasep);
            if (requiredStepRejectp)
                VL_DO_DANGLING(requiredStepRejectp->deleteTree(), requiredStepRejectp);
            if (matchCondp) return new AstLogAnd{flp, terminalActivep, sampledClone(matchCondp)};
            return terminalActivep;
        }
        // Assert/assume: output = !reject
        AstNodeExpr* rejectp = nullptr;
        if (matchCondp && rejectBasep) {
            rejectp
                = new AstLogAnd{flp, rejectBasep, new AstLogNot{flp, sampledClone(matchCondp)}};
        } else if (rejectBasep) {
            VL_DO_DANGLING(rejectBasep->deleteTree(), rejectBasep);
        }
        if (outMatchpp) {
            AstNodeExpr* matchExprp = terminalActivep->cloneTreePure(false);
            if (matchCondp) matchExprp = new AstLogAnd{flp, matchExprp, sampledClone(matchCondp)};
            *outMatchpp = matchExprp;
        }
        if (terminalActivep) VL_DO_DANGLING(terminalActivep->deleteTree(), terminalActivep);
        if (throughoutRejectp) rejectp = orExprs(flp, rejectp, throughoutRejectp);
        if (requiredStepRejectp) rejectp = orExprs(flp, rejectp, requiredStepRejectp);
        if (!rejectp) return new AstConst{flp, AstConst::BitTrue{}};
        AstNodeExpr* const resultExprp = new AstLogNot{flp, rejectp};
        return resultExprp;
    }

    explicit SvaNfaLowering(AstNodeModule* modp)
        : m_modp{modp}
        , m_u32DTypep{modp->findBasicDType(VBasicDTypeKwd::UINT32)} {}
    ~SvaNfaLowering() {
        V3Stats::addStatSum("Assertions, NFA delay ring edge visits", m_statDelayRingEdgeVisits);
        V3Stats::addStatSum("Assertions, NFA link edge visits", m_statLinkEdgeVisits);
        V3Stats::addStatSum("Assertions, NFA implied guards omitted", m_statImpliedGuards);
    }

    // State, match/action conditions, and final checks all read zero for killed attempts.
    void gateScopedStateReads() {
        if (m_scopedStateValidity.empty()) return;
        std::vector<std::pair<AstVarRef*, AstVar*>> reads;
        m_modp->foreach([&](AstVarRef* refp) {
            if (!refp->access().isReadOnly()) return;
            const auto it = m_scopedStateValidity.find(refp->varp());
            if (it != m_scopedStateValidity.end()) reads.emplace_back(refp, it->second);
        });
        for (const auto& read : reads) {
            AstVarRef* const refp = read.first;
            FileLine* const flp = refp->fileline();
            VNRelinker relink;
            refp->unlinkFrBack(&relink);
            relink.relink(new AstCond{flp, new AstVarRef{flp, read.second, VAccess::READ}, refp,
                                      newTypedConstp(flp, refp->dtypep(), 0)});
        }
    }

    // Lower NFA graph to synthesizable AstAlways blocks and raw result signals.
    // Links are combinational; Edges are registered (NBA).
    SignalSet lower(AstNodeCoverOrAssert* const assertp, SvaGraph& graph,
                    AstSenTree* const senTreep, AstNodeExpr* const matchCondp,
                    AstNodeExpr* const disableExprp, const bool needThreadFailCount,
                    const bool needThroughoutThreadFailCount, const bool countMatches,
                    const bool countTerminalFail) {
        FileLine* const flp = assertp->fileline();
        UASSERT_OBJ(!graph.m_lowered, assertp, "NFA graph lowered more than once");
        graph.m_lowered = true;
        AstCover* const coverp = VN_CAST(assertp, Cover);
        const bool isSeqEvent = coverp && coverp->isSeqEvent();
        const VAssertType assertType
            = isSeqEvent ? VAssertType{VAssertType::INTERNAL} : assertp->userType();
        const VAssertDirectiveType directiveType
            = isSeqEvent ? VAssertDirectiveType{VAssertDirectiveType::INTERNAL}
                         : assertp->directive();
        const std::string baseName = m_names.get("");

        // Number vertices with sequential colors for array indexing.
        int N = 0;
        for (V3GraphVertex& vtxr : graph.m_graph.vertices()) { vtxr.color(N++); }
        std::vector<SvaStateVertex*> vtx(N, nullptr);
        for (V3GraphVertex& vtxr : graph.m_graph.vertices()) {
            vtx[vtxr.color()] = static_cast<SvaStateVertex*>(&vtxr);
        }

        // Allocate per-vertex lowering data (stored via V3GraphVertex::userp()).
        std::vector<SvaVertexData> vertexData(N);
        for (int i = 0; i < N; ++i) vtx[i]->userp(&vertexData[i]);

        // Identify registered vertices (targets of clocked edges).
        for (int i = 0; i < N; ++i) {
            for (const V3GraphEdge& edger : vtx[i]->outEdges()) {
                const SvaTransEdge& tedger = static_cast<const SvaTransEdge&>(edger);
                const int toIdx = tedger.toVtxp()->color();
                if (tedger.m_consumesCycle && tedger.toVtxp() != graph.m_matchVertexp
                    && !tedger.toVtxp()->m_isRejectSink) {
                    vtx[toIdx]->datap()->needsReg = true;
                }
            }
        }

        // A packed range ring can emit several live endpoints without needing per-slot counts.
        // Widen only a ring whose input can already carry multiplicity.
        std::vector<bool> ringNeedsMultiplicity(N);
        if (countMatches) {
            std::vector<bool> stateMayHaveMultiplicity(N);
            std::vector<int> multiplicityWork;
            for (int i = 0; i < N; ++i) {
                const bool multipleInputs = vtx[i]->inEdges().size() > 1;
                const bool isRing = vtx[i]->m_delayRingSize;
                ringNeedsMultiplicity[i] = isRing && multipleInputs;
                const bool startsMultiplicity = isRing
                                                    ? !vtx[i]->m_isFixedDelayRing
                                                    : multipleInputs && !vtx[i]->datap()->needsReg;
                if (startsMultiplicity) {
                    stateMayHaveMultiplicity[i] = true;
                    multiplicityWork.push_back(i);
                }
            }
            for (size_t wi = 0; wi < multiplicityWork.size(); ++wi) {
                for (const V3GraphEdge& edger : vtx[multiplicityWork[wi]]->outEdges()) {
                    const SvaTransEdge& tedger = static_cast<const SvaTransEdge&>(edger);
                    const int ti = tedger.toVtxp()->color();
                    const bool isRing = vtx[ti]->m_delayRingSize;
                    if (isRing) ringNeedsMultiplicity[ti] = true;
                    // Match and reject sinks have no outgoing edges, so they stop naturally.
                    const bool stopsMultiplicity = !isRing && vtx[ti]->datap()->needsReg;
                    if (stateMayHaveMultiplicity[ti] || stopsMultiplicity) { continue; }
                    stateMayHaveMultiplicity[ti] = true;
                    multiplicityWork.push_back(ti);
                }
            }
        }

        const bool asyncDisable = isAsyncDisable(disableExprp);
        // Registers cleared on a rising disable are also written by their clocked block.
        FileLine* const regFlp = asyncDisable ? new FileLine{flp} : flp;
        if (asyncDisable) regFlp->warnOff(V3ErrorCode::MULTIDRIVEN, true);

        AstVar* const killVarp
            = new AstVar{flp, VVarType::MODULETEMP, baseName + "__kill", m_u32DTypep};
        killVarp->lifetime(VLifetime::STATIC_EXPLICIT);
        m_modp->addStmtsp(killVarp);
        for (int i = 0; i < N; ++i) {
            if (vtx[i]->m_isAndCombiner) {
                const std::string base = baseName + "__a" + std::to_string(i);
                AstVar* const lp = new AstVar{regFlp, VVarType::MODULETEMP, base + "_doneL",
                                              m_modp->findBitDType()};
                lp->lifetime(VLifetime::STATIC_EXPLICIT);
                m_modp->addStmtsp(lp);
                vtx[i]->datap()->doneLVarp = lp;
                AstVar* const rp = new AstVar{regFlp, VVarType::MODULETEMP, base + "_doneR",
                                              m_modp->findBitDType()};
                rp->lifetime(VLifetime::STATIC_EXPLICIT);
                m_modp->addStmtsp(rp);
                vtx[i]->datap()->doneRVarp = rp;
                continue;
            }
            if (vtx[i]->m_delayRingSize) {
                const std::string base = baseName + "__d" + std::to_string(i);
                const bool storesCounts = countMatches && ringNeedsMultiplicity[i];
                AstNodeDType* ringDTypep = nullptr;
                if (storesCounts) {
                    // int unsigned ring [size];
                    ringDTypep = new AstUnpackArrayDType{
                        flp, m_u32DTypep,
                        new AstRange{flp, static_cast<int>(vtx[i]->m_delayRingSize - 1), 0}};
                    v3Global.rootp()->typeTablep()->addTypesp(ringDTypep);
                } else {
                    // bit [size-1:0] ring;
                    ringDTypep = m_modp->findBitDType(vtx[i]->m_delayRingSize,
                                                      vtx[i]->m_delayRingSize, VSigning::UNSIGNED);
                }
                AstVar* const ringp
                    = new AstVar{flp, VVarType::MODULETEMP, base + "_ring", ringDTypep};
                ringp->lifetime(VLifetime::STATIC_EXPLICIT);
                m_modp->addStmtsp(ringp);
                vtx[i]->datap()->delayRingVarp = ringp;
                vtx[i]->datap()->delayRingCounts = storesCounts;
                AstVar* const headp
                    = new AstVar{flp, VVarType::MODULETEMP, base + "_head",
                                 storesCounts ? m_u32DTypep : m_modp->findBitDType()};
                headp->lifetime(VLifetime::STATIC_EXPLICIT);
                m_modp->addStmtsp(headp);
                vtx[i]->datap()->delayRingHeadVarp = headp;
                // int unsigned idx;
                AstVar* const idxp
                    = new AstVar{regFlp, VVarType::MODULETEMP, base + "_idx", m_u32DTypep};
                idxp->lifetime(VLifetime::STATIC_EXPLICIT);
                m_modp->addStmtsp(idxp);
                vtx[i]->datap()->delayRingIdxVarp = idxp;
                // int unsigned live_count;
                AstVar* const liveCountVarp
                    = new AstVar{regFlp, VVarType::MODULETEMP, base + "_liveCount", m_u32DTypep};
                liveCountVarp->lifetime(VLifetime::STATIC_EXPLICIT);
                m_modp->addStmtsp(liveCountVarp);
                vtx[i]->datap()->delayRingLiveCountVarp = liveCountVarp;
                AstVar* const wrappedp = new AstVar{regFlp, VVarType::MODULETEMP,
                                                    base + "_wrapped", m_modp->findBitDType()};
                wrappedp->lifetime(VLifetime::STATIC_EXPLICIT);
                m_modp->addStmtsp(wrappedp);
                vtx[i]->datap()->delayRingWrappedVarp = wrappedp;
                continue;
            }
            if (!vtx[i]->datap()->needsReg) continue;
            if (vtx[i] == graph.m_startVertexp || vtx[i]->m_isMatch) continue;
            const std::string varName = baseName + "__s" + std::to_string(i);
            AstVar* const varp
                = new AstVar{regFlp, VVarType::MODULETEMP, varName, m_modp->findBitDType()};
            varp->lifetime(VLifetime::STATIC_EXPLICIT);
            m_modp->addStmtsp(varp);
            vtx[i]->datap()->stateVarp = varp;
        }

        // IEEE 1800-2023 20.11: Kill invalidates existing attempts immediately, even
        // if On and a new sampling edge occur in the same time slot.
        AstVar* scopedValidp = nullptr;
        if (AstVar* const scopedKillp = assertp->scopedKillp()) {
            AstVar* const seenp
                = new AstVar{flp, VVarType::MODULETEMP, baseName + "__scopedKill", m_u32DTypep};
            scopedValidp = new AstVar{flp, VVarType::MODULETEMP, baseName + "__scopedValid",
                                      m_modp->findBitDType()};
            m_modp->addStmtsp(seenp);
            m_modp->addStmtsp(scopedValidp);
            m_modp->addStmtsp(newAssertAlways(
                flp, VAlwaysKwd::ALWAYS_COMB, nullptr,
                new AstAssign{flp, new AstVarRef{flp, scopedValidp, VAccess::WRITE},
                              new AstEq{flp, new AstVarRef{flp, seenp, VAccess::READ},
                                        new AstVarRef{flp, scopedKillp, VAccess::READ}}}));
            m_modp->addStmtsp(
                newAssertAlways(flp, VAlwaysKwd::ALWAYS, senTreep->cloneTree(false),
                                new AstAssignDly{flp, new AstVarRef{flp, seenp, VAccess::WRITE},
                                                 new AstVarRef{flp, scopedKillp, VAccess::READ}}));
        }
        // Build lowering context for phase sub-functions.
        LowerCtx c{flp,           senTreep,     disableExprp, matchCondp, assertType,
                   directiveType, scopedValidp, killVarp,     graph};

        // Phase 1: Resolve combinational Links.
        AstNodeExpr* const triggerExprp = isSeqEvent ? new AstConst{flp, AstConst::BitTrue{}}
                                                     : V3AssertCommon::assertionOnCond(assertp);
        resolveLinks(c, triggerExprp, countMatches);
        VL_DO_DANGLING(triggerExprp->deleteTree(), triggerExprp);

        // Phase 2/2b/2c: Emit NBA register updates and in-place delay-ring writes.
        emitStateRegisterNba(c);
        emitDelayRingUpdates(c);
        emitAndCombinerDoneLatchNba(c);
        emitKillAckNba(c);

        // Phase 3/3a/3b: Compute terminal match/reject signals (cleans up stateSig).
        const SignalSet sigs
            = computeSignals(c, needThreadFailCount, needThroughoutThreadFailCount, countMatches,
                             countTerminalFail);

        // Strong s_always[m:n] end-of-simulation liveness: if any in-window state
        // is still set at $finish, the universal-quantifier window never completed
        // (IEEE 1800-2023 16.12.11 strong semantics). Fire the assertion failure
        // from a final block; V3Assert turns the DT_ERROR display into the standard
        // "Assertion failed in %m" message.
        // pending = |{strong state registers, strong delay live counts != 0};
        AstNodeExpr* pendingp = nullptr;
        for (int i = 0; i < N; ++i) {
            if (!vtx[i]->m_strongPending) continue;
            AstNodeExpr* pendingExprp = nullptr;
            if (vtx[i]->datap()->stateVarp) {
                pendingExprp = new AstVarRef{flp, vtx[i]->datap()->stateVarp, VAccess::READ};
            } else if (vtx[i]->m_strongAlwaysRing) {
                pendingExprp
                    = delayRingHasLiveThreadsp(flp, vtx[i]->datap()->delayRingLiveCountVarp);
            } else {
                continue;
            }
            if (!pendingp) {
                pendingp = pendingExprp;
            } else {
                pendingp = new AstLogOr{flp, pendingp, pendingExprp};
            }
        }
        if (pendingp) {
            AstCExpr* const assertOnp
                = new AstCExpr{flp, AstCExpr::Pure{}, "vlSymsp->_vm_contextp__->assertOn()", 1};
            AstNodeExpr* const condp = new AstLogAnd{flp, assertOnp, pendingp};
            // The action block belongs to the directive (IEEE 1800-2023 16.14.6)
            AstNodeStmt* firep;
            AstAssert* const assertNodep = VN_CAST(assertp, Assert);
            if (AstNodeStmt* const failsp = assertNodep ? assertNodep->failsp() : nullptr) {
                firep = failsp->cloneTree(true);
            } else {
                AstDisplay* const dispp
                    = new AstDisplay{flp, VDisplayType::DT_ERROR, "", nullptr, nullptr};
                dispp->fmtp()->timeunit(m_modp->timeunit());
                firep = dispp;
                if (v3Global.opt.stopFail()) firep->addNext(new AstStop{flp, false});
            }
            AstNodeExpr* const enabledp
                = V3AssertCommon::actionOnCond(assertp, VAssertAction::FAIL);
            m_modp->addStmtsp(
                new AstFinal{flp, new AstIf{flp, new AstLogAnd{flp, condp, enabledp}, firep}});
        }

        // Clear userp on every vertex before vertexData is destroyed.
        for (int i = 0; i < N; ++i) vtx[i]->userp(nullptr);
        return sigs;
    }
};

}  // namespace

//######################################################################
// Top-level visitor

class AssertNfaVisitor final : public VNVisitor {
    // STATE
    AstNodeModule* m_modp = nullptr;  // Current module being processed
    AstNodeModule* m_staticModp = nullptr;  // Lexical static scope owning class method clocks
    V3UniqueNames m_attemptNames{"__VassertAttempt"};  // Class attempt clocks and sampled signals
    AstClocking* m_defaultClockingp = nullptr;  // Default clocking
    AstDefaultDisable* m_defaultDisablep = nullptr;  // Default disable iff
    SvaNfaLowering* m_loweringp = nullptr;  // NFA-to-hardware lowering engine
    AstSenTree* m_sampledValueClockp = nullptr;  // Inherited clock during scoped attachment
    V3UniqueNames m_propTempNames{"__VnfaSampled"};  // Hoisted $sampled(propp) temps
    // Rejected attempts at the evaluation clock
    V3UniqueNames m_failCountNames{"__VnfaFailCount"};

    template <typename T_Node>
    void visitSampledValue(T_Node* const nodep) {
        if (m_sampledValueClockp && !nodep->sentreep()) {
            nodep->sentreep(m_sampledValueClockp->cloneTree(true));
        }
        iterateChildren(nodep);
    }

    // Wire match vertex and mid-window sources for a successful NFA build.
    static void wireMatchAndMidSources(SvaGraph& graph, const BuildResult& result, FileLine* flp) {
        graph.createMatchVertex();
        // Skip the main term Link when midSources already cover every
        // end-of-match (cover_sequence path); otherwise the per-mid extraction
        // double-counts via the merge vertex.
        if (!result.termIsMidMerge) { graph.addLink(result.termVertexp, graph.m_matchVertexp); }
        for (SvaStateVertex* srcVtxp : result.midSources) {
            AstNodeExpr* condp = nullptr;
            for (AstNodeExpr* const tcp : srcVtxp->m_guardps) {
                AstNodeExpr* const tcClonep = tcp->cloneTreePure(false);
                condp = condp ? new AstLogAnd{flp, condp, tcClonep} : tcClonep;
            }
            graph.addLink(srcVtxp, graph.m_matchVertexp, condp);
            srcVtxp->m_isUnbounded = true;
        }
    }

    static bool hasMultiCycleExpr(const AstNode* nodep) {
        return nodep->exists([](const AstNode* np) {
            if (const auto* const ep = VN_CAST(np, NodeExpr)) return ep->isMultiCycleSva();
            return false;
        });
    }

    static VPropStrength effectiveAssertPropStrength(const AstPropSpec* const propSpecp) {
        if (propSpecp->propStrength() != VPropStrength::DEFAULT) return propSpecp->propStrength();
        return propSpecp->fileline()->language() <= V3LangCode::L1800_2005 ? VPropStrength::STRONG
                                                                           : VPropStrength::WEAK;
    }

    // Bare `assert property (p until q)` with boolean operands stays on
    // V3AssertPre's AstLoop lowering, which preserves per-attempt action-block
    // firings that this NFA's single-bit aggregated state cannot. Strong bare
    // forms are also lowered there. NFA still owns sequence operands and any
    // embedding inside a multi-cycle context (implication consequent, or/and
    // operands, etc.).
    static bool isBareTopLevelUntil(AstNode* propp) {
        AstNode* p = propp;
        if (AstPropSpec* const specp = VN_CAST(p, PropSpec)) p = specp->propp();
        while (AstLogNot* const notp = VN_CAST(p, LogNot)) p = notp->lhsp();
        AstUntil* const untilp = VN_CAST(p, Until);
        if (!untilp) return false;
        const auto hasSeq = [](const AstNodeExpr* ep) {
            return ep->exists([](const AstNodeExpr* np) { return np->isMultiCycleSva(); });
        };
        if (hasSeq(untilp->lhsp()) || hasSeq(untilp->rhsp())) return false;
        return true;
    }

    struct PropertyParts final {
        AstNodeExpr* triggerExprp = nullptr;
        AstNodeExpr* seqExprp = nullptr;
        bool isOverlapped = true;
        bool hasImplication = false;
        bool isFollowedBy = false;  // True for #-# / #=# (non-vacuous-fail on antecedent miss)
    };

    static PropertyParts decomposeProperty(AstNode* propp) {
        PropertyParts parts;
        if (AstPropSpec* const specp = VN_CAST(propp, PropSpec)) { propp = specp->propp(); }
        if (AstImplication* const implp = VN_CAST(propp, Implication)) {
            parts.hasImplication = true;
            parts.isOverlapped = implp->isOverlapped();
            parts.isFollowedBy = implp->isFollowedBy();
            parts.triggerExprp = implp->lhsp();
            parts.seqExprp = implp->rhsp();
        } else if (AstNodeExpr* const exprp = VN_CAST(propp, NodeExpr)) {
            parts.triggerExprp = nullptr;
            parts.seqExprp = exprp;
        }
        return parts;
    }

    static bool canSplitImplicationPassActions(const PropertyParts& parts) {
        UASSERT(parts.hasImplication,
                "Implication pass action split requested without implication");
        UASSERT(parts.triggerExprp, "Implication pass action split requested without trigger");
        // Direct vacuous/nonvacuous classification uses the antecedent value in the current
        // assertion attempt. Leave delayed antecedents on the existing NFA pass path.
        return !hasMultiCycleExpr(parts.triggerExprp);
    }

    static void splitImplicationPassActions(AstAssert* assertp, const PropertyParts& parts) {
        FileLine* const flp = assertp->fileline();

        AstNodeStmt* const passsp = assertp->passsp()->unlinkFrBackWithNext();
        AstNodeStmt* splitsp = nullptr;

        if (!parts.isFollowedBy) {
            VN_AS(assertp->propp(), PropSpec)->hasVacuousPass(true);
            AstNodeExpr* const vacuousp
                = new AstLogAnd{flp, V3AssertCommon::assertionOnCond(assertp),
                                new AstLogNot{flp, sampledClone(parts.triggerExprp)}};
            AstNodeStmt* const vacuousBodyp = passsp->cloneTree(true);
            splitsp = newPassOnIf(flp, vacuousp, vacuousBodyp, assertp, /*vacuous=*/true);
        }

        AstIf* const nonvacuousp = newPassOnIf(flp, new AstConst{flp, AstConst::BitTrue{}}, passsp,
                                               assertp, /*vacuous=*/false);
        splitsp = AstNode::addNextNull<AstNodeStmt>(splitsp, nonvacuousp);
        assertp->addPasssp(splitsp);
    }

    // On a PropSpec-wrapped assertion whose NFA build failed with a semantic
    // error (errorEmitted), replace the body with a BitFalse const so later
    // passes see a well-formed AST. Returns true if replaced.
    void replaceBodyOnBuildError(FileLine* flp, AstPropSpec* propSpecp, bool errorEmitted) {
        if (!errorEmitted) return;
        AstNode* const innerPropp = propSpecp->propp();
        innerPropp->replaceWith(new AstConst{flp, AstConst::BitFalse{}});
        VL_DO_DANGLING(pushDeletep(innerPropp), innerPropp);
    }

    // Hoist a leading clocking event (IEEE 1800-2023 16.7):
    bool hoistClockedSeq(AstPropSpec* specp) {
        while (AstSClocked* const clockedp = VN_CAST(specp->propp(), SClocked)) {
            if (specp->sensesp()) {
                clockedp->v3warn(E_UNSUPPORTED, "Unsupported: multiclocked sequence or property");
                replaceBodyOnBuildError(specp->fileline(), specp, true);
                return true;
            }
            specp->addSensesp(clockedp->sensesp()->unlinkFrBackWithNext());
            AstNodeExpr* const bodyp = clockedp->exprp()->unlinkFrBack();
            clockedp->replaceWith(bodyp);
            VL_DO_DANGLING(pushDeletep(clockedp), clockedp);
        }
        // A clocking event anywhere else in the sequence is not supported.
        const AstSClocked* nestedp = nullptr;
        specp->propp()->foreach([&](const AstSClocked* p) {
            if (!nestedp) nestedp = p;
        });
        if (nestedp) {
            nestedp->v3warn(E_UNSUPPORTED,
                            "Unsupported: clocking event inside sequence expression");
            replaceBodyOnBuildError(specp->fileline(), specp, true);
            return true;
        }
        return false;
    }

    // Build the NFA graph for a property body, handling both the antecedent
    // |-> consequent and simple sequence cases. Returns the consequent/body
    // BuildResult (invalid on parse/build failure).
    BuildResult buildAssertionGraph(SvaNfaBuilder& builder, SvaGraph& graph, AstNodeExpr* seqBodyp,
                                    const PropertyParts& parts, FileLine* flp) {
        if (!parts.hasImplication) return builder.build(seqBodyp);

        graph.m_startVertexp = graph.createStateVertex();
        return builder.buildImplicationEdges(parts.triggerExprp, seqBodyp, graph.m_startVertexp,
                                             parts.isOverlapped, parts.isFollowedBy,
                                             parts.triggerExprp, flp);
    }

    static bool splitsImplicationPasssp(const AstNodeCoverOrAssert* assertp,
                                        const PropertyParts& parts) {
        const AstAssert* const assertAssertp = VN_CAST(assertp, Assert);
        return assertAssertp && assertAssertp->passsp() && parts.hasImplication
               && canSplitImplicationPassActions(parts);
    }

    // Takes ownership of outputp, and of matchp, matchCountp and threadFailCountp if non-null
    void finishDirective(AstNodeCoverOrAssert* assertp, const PropertyParts& parts,
                         AstSenTree* senTreep, AstNodeExpr* outputp, AstNodeExpr* matchp,
                         AstNodeExpr* matchCountp, AstNodeExpr* threadFailCountp) {
        AstNodeExpr* outputExprp = outputp;
        FileLine* const flp = assertp->fileline();
        AstPropSpec* const propp = VN_AS(assertp->propp(), PropSpec);
        AstAssert* const assertAssertp = VN_CAST(assertp, Assert);
        // Even a single successful attempt can coincide with several failures.
        // Keep the pass action on its own count, outside the failure replay.
        if (matchp) {
            UASSERT_OBJ(!matchCountp, assertp, "Multiple sources for the same match count");
            matchCountp = matchp;
        }
        if (matchCountp) {
            propp->matchCountp(matchCountp);
            if (!assertAssertp) {
                VL_DO_DANGLING(outputExprp->deleteTree(), outputExprp);
                outputExprp = new AstNeq{flp, matchCountp->cloneTreePure(false),
                                         newTypedConstp(flp, matchCountp->dtypep(), 0)};
            }
        }

        if (splitsImplicationPasssp(assertp, parts)) {
            // A simple antecedent can pass vacuously while older attempts pass or fail.
            // Match counts belong only to the nonvacuous part of the pass action.
            if (!matchCountp) { propp->matchCountp(new AstConst{flp, AstConst::BitFalse{}}); }
            splitImplicationPassActions(assertAssertp, parts);
        }
        if (threadFailCountp) {
            // V3Assert supplies the default fail action when the directive has no user
            // action block. Pass it the same sampled count as an explicit fail action.
            AstVar* const countp = new AstVar{flp, VVarType::MODULETEMP, m_failCountNames.get(""),
                                              threadFailCountp->dtypep()};
            countp->lifetime(VLifetime::STATIC_EXPLICIT);
            m_modp->addStmtsp(countp);
            m_modp->addStmtsp(newAssertAlways(
                flp, VAlwaysKwd::ALWAYS, senTreep->cloneTree(false),
                new AstAssign{flp, new AstVarRef{flp, countp, VAccess::WRITE}, threadFailCountp}));
            propp->failCountp(countp);
        }

        AstNode* const innerPropp = propp->propp();
        innerPropp->replaceWith(outputExprp);
        VL_DO_DANGLING(pushDeletep(innerPropp), innerPropp);
    }

    // Replace one VarRef to a captured local var with $past(rhs, K)
    // (or rhs inline when K == 0). No-op if refp is not in matchMap.
    void substituteMatchItemRef(AstVarRef* refp, unsigned K,
                                const std::unordered_map<const AstVar*, AstNodeExpr*>& matchMap) {
        const auto it = matchMap.find(refp->varp());
        if (it == matchMap.end()) return;
        AstNodeExpr* newp = it->second->cloneTreePure(false);
        if (K > 0) {
            AstConst* const ticksp = new AstConst{refp->fileline(), AstConst::WidthedValue{}, 32,
                                                  static_cast<uint32_t>(K)};
            AstPast* const pastp = new AstPast{refp->fileline(), newp, ticksp, nullptr,
                                               /* propertyTiming */ true};
            pastp->dtypeFrom(newp);
            newp = pastp;
        }
        refp->replaceWith(newp);
        VL_DO_DANGLING(pushDeletep(refp), refp);
        return;
    }

    // Recursively walk a consequent. Returns cycle length consumed and
    // substitutes each VarRef to a captured local var with $past(rhs, K)
    // (or rhs inline when K == 0). Reports E_UNSUPPORTED on non-constant
    // delays or composite sequence operators and returns -1 on failure.
    int
    walkSubstituteMatchItems(AstNodeExpr* nodep, unsigned K,
                             const std::unordered_map<const AstVar*, AstNodeExpr*>& matchItems) {
        if (AstSExpr* const sexprp = VN_CAST(nodep, SExpr)) {
            // IEEE 1800-2023 16.9.2: cycle_delay's lhsp is a constant_expression
            // and the delay form in a sequence is always `##N`, folded by
            // V3Const + V3Param before V3AssertNfa. Range form `##[m:n]` is the
            // only user-visible reject here.
            AstDelay* const delayp = VN_AS(sexprp->delayp(), Delay);
            UASSERT_OBJ(delayp->isCycleDelay() && VN_IS(delayp->lhsp(), Const), sexprp,
                        "SVA cycle delay must have a constant lhsp");
            if (delayp->isRangeDelay()) {
                sexprp->v3warn(E_UNSUPPORTED, "Unsupported: property local variable used across "
                                              "non-constant cycle delay in consequent"
                                              " (IEEE 1800-2023 16.10)");
                return -1;
            }
            const unsigned delayCycles = VN_AS(delayp->lhsp(), Const)->toUInt();
            int preLen = 0;
            if (AstNodeExpr* const prep = sexprp->preExprp()) {
                preLen = walkSubstituteMatchItems(prep, K, matchItems);
                if (preLen < 0) return -1;
            }
            const int bodyLen
                = walkSubstituteMatchItems(sexprp->exprp(), K + preLen + delayCycles, matchItems);
            if (bodyLen < 0) return -1;
            return preLen + delayCycles + bodyLen;
        }
        if (nodep->isMultiCycleSva()) {
            nodep->v3warn(E_UNSUPPORTED, "Unsupported: property local variable used across "
                                         "composite sequence operator in consequent"
                                         " (IEEE 1800-2023 16.10)");
            return -1;
        }
        std::vector<AstVarRef*> refs;
        nodep->foreach([&refs](AstVarRef* p) { refs.push_back(p); });
        for (AstVarRef* const refp : refs) substituteMatchItemRef(refp, K, matchItems);
        return 0;
    }

    // Lower property-local match-item assignments before NFA construction.
    // Without this, the antecedent's AstExprStmt(<x = rhs_expr>, antBool)
    // survives into every NFA edge as a continuous-alias side-effect, so the
    // local-var temp tracks the current cycle's rhs_expr rather than the
    // antecedent-match cycle's value -- wrong for `|-> ##N` and `|=> ##N`
    // with N > 0 (issue #7587). Each consequent reference to the local var
    // is replaced with `$past(rhs_expr, K)` where K = (overlapped ? 0 : 1)
    // plus any accumulated `##N` delay. Returns true if E_UNSUPPORTED was
    // emitted; caller must replace the body with BitFalse and bail.
    bool liftMatchItemSubstitutions(PropertyParts& parts, AstNodeExpr* seqBodyp) {
        if (!parts.hasImplication) return false;
        AstExprStmt* const exprStmtp = VN_CAST(parts.triggerExprp, ExprStmt);
        if (!exprStmtp) return false;
        // IEEE 1800-2023 16.10 BNF requires `(expr, match_item {, match_item})`
        // with at least one match item; V3LinkParse only emits ExprStmt for
        // this form and only emits AstAssign with VarRef LHS for each item.
        std::unordered_map<const AstVar*, AstNodeExpr*> matchItems;
        for (AstNode* const stmtp : exprStmtp->stmtspList()) {
            AstAssign* const assignp = VN_AS(stmtp, Assign);
            AstVarRef* const lhsRefp = VN_AS(assignp->lhsp(), VarRef);
            matchItems[lhsRefp->varp()] = assignp->rhsp();
        }
        const unsigned startK = parts.isOverlapped ? 0 : 1;
        const int length = walkSubstituteMatchItems(seqBodyp, startK, matchItems);
        // Match-item substitution / strip mutates ancestor purity. Release
        // builds don't auto-clear caches on edits, so refresh here.
        VIsCached::clearCacheTree();
        if (length < 0) return true;
        AstNodeExpr* const antBoolp = exprStmtp->resultp()->unlinkFrBack();
        exprStmtp->replaceWith(antBoolp);
        VL_DO_DANGLING(pushDeletep(exprStmtp), exprStmtp);
        parts.triggerExprp = antBoolp;
        return false;
    }

    // Outcome counts for a property if/case are wrong in an outcome-multiplying
    // context. Returns that context, or nullptr when the shape is supported.
    static const char* unsupportedPropertyControl(const AstNodeCoverOrAssert* assertp,
                                                  const AstNodeExpr* seqBodyp, bool negated) {
        if (!hasPropertyControlConjunction(seqBodyp)) return nullptr;
        if (negated) return "negation";
        if (VN_IS(assertp, Cover)) return "cover";
        if (VN_AS(assertp, Assert)->passsp()) return "a pass action";
        return nullptr;
    }

    // Reject unsupported shapes.
    // Returns the PropSpec to lower, or nullptr when fully handled here.
    AstPropSpec* prepareAssertionProp(AstNodeCoverOrAssert* assertp) {
        bool classifyPass = false;
        if (AstPropSpec* const specp = VN_CAST(assertp->propp(), PropSpec)) {
            // Blackbox only the ranged eventually, leaving surrounding sequences to the NFA.
            specp->propp()->foreach([this](AstEventually* ep) {
                if (!ep->loBoundp()) return;
                ep->v3warn(E_UNSUPPORTED,
                           "Unsupported: " << ep->verilogKwd() << "[] (in property expression)");
                ep->replaceWith(new AstConst{ep->fileline(), AstConst::BitTrue{}});
                VL_DO_DANGLING(pushDeletep(ep), ep);
            });
            // Even a single-cycle implication has distinct vacuous and
            // nonvacuous pass actions (IEEE 1800-2023 16.14.8).
            const AstAssert* const assertionp = VN_CAST(assertp, Assert);
            const AstImplication* const implicationp = VN_CAST(specp->propp(), Implication);
            classifyPass = assertionp && assertionp->passsp() && implicationp
                           && !implicationp->isFollowedBy();
            // Leave a chain of property instances to V3AssertPre: the NFA lowering
            // reports one fail for attempts failing in the same cycle, e.g. after a goto
            // repetition antecedent, but each attempt fails (IEEE 1800-2023 16.14.1).
            if (specp->fromInstanceChain() && (!classifyPass || hasMultiCycleExpr(specp)))
                return nullptr;
            if (hoistClockedSeq(specp)) return nullptr;
        }

        AstPropSpec* const propp = VN_AS(assertp->propp(), PropSpec);
        if (!VN_IS(assertp, Cover)
            && effectiveAssertPropStrength(propp) == VPropStrength::STRONG) {
            propp->v3warn(E_UNSUPPORTED,
                          "Unsupported: strong property in " + assertp->verilogKwd() + ".");
            replaceBodyOnBuildError(assertp->fileline(), propp, /*errorEmitted=*/true);
            return nullptr;
        }

        if (!hasMultiCycleExpr(propp) && !classifyPass) return nullptr;
        if (isBareTopLevelUntil(propp)) return nullptr;

        // 's_eventually p' is '1'b1 s_until p' (IEEE 1800-2023 16.12.12, 16.12.13).
        // A multi-cycle 'p' is left to V3AssertPre, which reports it as unsupported.
        propp->foreach([this](AstEventually* ep) {
            if (hasMultiCycleExpr(ep->exprp())) return;
            FileLine* const flp = ep->fileline();
            ep->replaceWith(new AstUntil{flp, new AstConst{flp, AstConst::BitTrue{}},
                                         ep->exprp()->unlinkFrBack(), /*strong=*/true,
                                         /*overlapping=*/false});
            VL_DO_DANGLING(pushDeletep(ep), ep);
        });
        return propp;
    }

    AstNodeExpr* methodScopeRef(FileLine* flp, AstVar* varp) {
        if (AstVar* const instp = VN_AS(m_modp, Class)->instancep()) {
            varp->sensIfacep(m_staticModp);
            return new AstMemberRef{flp, new AstVarRef{flp, instp, VAccess::READ}, varp};
        }
        return new AstVarRef{flp, varp, VAccess::READ};
    }

    AstNodeExpr* methodSample(FileLine* flp, AstNodeExpr* leafp, AstSenTree* clockp) {
        AstNodeExpr* exprp = leafp->cloneTreePure(false);
        // Static signals are sampled at the clock. Automatic arguments are
        // already captured by the detached method call.
        std::vector<std::pair<AstNodeExpr*, AstNodeExpr*>> statics;
        AstVar* const instp = VN_AS(m_modp, Class)->instancep();
        exprp->foreach([&](AstMemberRef* memberp) {
            const AstVarRef* const fromp = VN_CAST(memberp->fromp(), VarRef);
            if (fromp && fromp->varp() == instp) {
                statics.emplace_back(memberp, new AstVarRef{flp, memberp->varp(), VAccess::READ});
            }
        });
        exprp->foreach([&](AstNodeVarRef* refp) {
            if (refp->varp()->lifetime().isStatic() && refp->varp() != instp) {
                statics.emplace_back(refp, refp->cloneTreePure(false));
            }
        });
        for (const auto& pair : statics) {
            AstNodeExpr* const refp = pair.first;
            AstVar* const sampledVarp = new AstVar{flp, VVarType::MODULETEMP,
                                                   m_attemptNames.get("Sample"), refp->dtypep()};
            sampledVarp->lifetime(VLifetime::STATIC_EXPLICIT);
            m_staticModp->addStmtsp(sampledVarp);
            AstNodeExpr* const replacementp = methodScopeRef(flp, sampledVarp);
            if (exprp == refp) {
                exprp = replacementp;
            } else {
                refp->replaceWith(replacementp);
            }
            pushDeletep(refp);
            m_staticModp->addStmtsp(new AstAlways{
                flp, VAlwaysKwd::ALWAYS, clockp->cloneTree(false),
                new AstAssignDly{flp, new AstVarRef{flp, sampledVarp, VAccess::WRITE},
                                 new AstSampled{flp, pair.second, pair.second->dtypep(), true}}});
        }
        return exprp;
    }

    // A procedural assertion starts only when execution reaches its statement. Each fork
    // captures the method receiver and inputs for this attempt (IEEE 1800-2023 16.14.6).
    // Only the clock source is shared; no class is scheduled as a static process.
    void classAttempt(AstNodeCoverOrAssert* assertp, AstPropSpec* specp) {
        FileLine* const flp = assertp->fileline();
        AstNodeExpr* const propBodyp = specp->propp();
        AstImplication* const implp = VN_CAST(propBodyp, Implication);
        SvaNfaBuilder::FixedChecks antecedent, consequent;
        AstSenItem* const sensesp = specp->sensesp() ? specp->sensesp()
                                    : m_defaultClockingp
                                        ? m_defaultClockingp->sentreep()->sensesp()
                                        : nullptr;
        if (!sensesp) return;  // V3AssertPre diagnoses the missing clock.
        if ((implp && !SvaNfaBuilder::methodChecks(implp->lhsp(), antecedent))
            || !SvaNfaBuilder::methodChecks(implp ? implp->rhsp() : propBodyp, consequent)) {
            assertp->v3warn(E_UNSUPPORTED,
                            "Unsupported: Variable-length or compound temporal property"
                            " in a class method");
            VL_DO_DANGLING(pushDeletep(assertp->unlinkFrBack()), assertp);
            return;
        }
        AstSenTree* const clockp = new AstSenTree{flp, sensesp->cloneTree(true)};
        // Explicit references to the declaring instance become ordinary module signals
        // in the static clock process.
        AstVar* const instp = VN_AS(m_modp, Class)->instancep();
        clockp->sensesp()->foreachAndNext([&](AstMemberRef* memberp) {
            const AstVarRef* const fromp = VN_CAST(memberp->fromp(), VarRef);
            if (fromp && fromp->varp() == instp) {
                memberp->replaceWith(new AstVarRef{flp, memberp->varp(), VAccess::READ});
                pushDeletep(memberp);
            }
        });
        AstVar* const eventp = new AstVar{flp, VVarType::MODULETEMP, m_attemptNames.get("Clock"),
                                          assertp->findBasicDType(VBasicDTypeKwd::EVENT)};
        v3Global.setHasEvents();
        eventp->lifetime(VLifetime::STATIC_EXPLICIT);
        m_staticModp->addStmtsp(eventp);
        m_staticModp->addStmtsp(new AstAlwaysReactive{
            flp, clockp,
            new AstFireEvent{flp, new AstVarRef{flp, eventp, VAccess::WRITE}, false}});
        const auto wait = [&](unsigned ticks) -> AstNodeStmt* {
            AstEventControl* const waitp = new AstEventControl{
                flp,
                new AstSenTree{
                    flp, new AstSenItem{flp, VEdgeType::ET_EVENT, methodScopeRef(flp, eventp)}},
                nullptr};
            if (ticks > 1) waitp->countp(new AstConst{flp, ticks});
            return waitp;
        };
        const auto stages = [&](const SvaNfaBuilder::FixedChecks& checks, AstNodeStmt* successp,
                                bool vacuous) {
            AstNodeStmt* nextp = successp;
            for (auto it = checks.rbegin(); it != checks.rend(); ++it) {
                AstNodeExpr* condp = nullptr;
                for (AstNodeExpr* const leafp : it->second) {
                    AstNodeExpr* const exprp = methodSample(flp, leafp, clockp);
                    condp = condp ? new AstLogAnd{flp, condp, exprp} : exprp;
                }
                nextp = new AstIf{flp, condp, nextp, new AstPExprClause{flp, vacuous, vacuous}};
                const auto earlier = std::next(it);
                const int delay = it->first - (earlier == checks.rend() ? 0 : earlier->first);
                if (delay) nextp = AstNode::addNext(wait(delay), nextp);
            }
            return nextp;
        };
        AstNodeStmt* stmtp = stages(consequent, new AstPExprClause{flp}, false);
        if (implp) {
            if (!implp->isOverlapped()) stmtp = AstNode::addNext(wait(1), stmtp);
            stmtp = stages(antecedent, stmtp, !implp->isFollowedBy());
        }
        AstCMethodHard* const triggeredp
            = new AstCMethodHard{flp, methodScopeRef(flp, eventp), VCMethod::EVENT_IS_TRIGGERED};
        triggeredp->dtypeSetBit();
        AstBegin* const bodyp = new AstBegin{flp, m_attemptNames.get(""), nullptr, true};
        bodyp->addStmtsp(new AstIf{flp, new AstNot{flp, triggeredp}, wait(1)});
        AstNodeExpr* const disablep = specp->disablep() ? specp->disablep()->unlinkFrBack()
                                      : m_defaultDisablep
                                          ? m_defaultDisablep->condp()->cloneTreePure(false)
                                          : nullptr;
        if (disablep) {
            if (stmtp->exists([](const AstEventControl*) { return true; })) {
                // Cancel throughout the evaluation interval, even between property clocks.
                AstFork* const racep = new AstFork{flp, VJoinType::JOIN_ANY};
                racep->addForksp(new AstForkItem{flp, stmtp});
                racep->addForksp(new AstForkItem{
                    flp, new AstWait{flp, disablep->cloneTreePure(false), nullptr}});
                stmtp = racep;
                stmtp->addNext(new AstDisableFork{flp});
            }
            stmtp = new AstIf{flp, new AstNot{flp, disablep}, stmtp};
        }
        bodyp->addStmtsp(stmtp);
        propBodyp->replaceWith(new AstPExpr{flp, bodyp, propBodyp->dtypep()});
        VL_DO_DANGLING(pushDeletep(propBodyp), propBodyp);
    }

    void processAssertion(AstNodeCoverOrAssert* assertp) {
        if (assertp->immediate()) return;

        AstPropSpec* const propp = prepareAssertionProp(assertp);
        if (VN_IS(m_modp, Class) && m_staticModp && VN_IS(assertp->propp(), PropSpec)) {
            classAttempt(assertp, VN_AS(assertp->propp(), PropSpec));
            return;
        }
        if (!propp) return;

        PropertyParts parts = decomposeProperty(propp);
        UASSERT_OBJ(parts.seqExprp, propp, "Property body must be an expression");

        // Unwrap `not` (IEEE 1800-2023 16.12.1); odd count -> negated semantics.
        AstNodeExpr* seqBodyp = parts.seqExprp;
        bool negated = false;
        while (AstLogNot* const notp = VN_CAST(seqBodyp, LogNot)) {
            negated = !negated;
            seqBodyp = notp->lhsp();
        }

        const char* const propertyControlp
            = unsupportedPropertyControl(assertp, seqBodyp, negated);

        // Substitute property-local match-item refs in consequent with
        // $past(rhs, K) before NFA build (IEEE 1800-2023 16.10).
        if (liftMatchItemSubstitutions(parts, seqBodyp)) {
            AstPropSpec* const psp = VN_CAST(assertp->propp(), PropSpec);
            UASSERT_OBJ(psp, assertp, "Concurrent assertion must have PropSpec");
            replaceBodyOnBuildError(assertp->fileline(), psp, /*errorEmitted=*/true);
            return;
        }

        AstCover* const coverp = VN_CAST(assertp, Cover);
        const bool isCoverSeq = coverp && coverp->isCoverSeq();
        // A sequence event control is not an assertion directive; no default
        // disable iff, no assertion control
        const bool isSeqEvent = coverp && coverp->isSeqEvent();
        // Inherit module defaults (IEEE 14.12, 16.15) when assertion has none.
        if (!propp->sensesp() && m_defaultClockingp) {
            propp->addSensesp(m_defaultClockingp->sentreep()->sensesp()->cloneTree(true));
        }
        if (!propp->disablep() && m_defaultDisablep && !isSeqEvent) {
            propp->disablep(m_defaultDisablep->condp()->cloneTreePure(true));
        }
        if (!propp->sensesp()) return;
        AstSenTree* senTreep
            = new AstSenTree{propp->fileline(), propp->sensesp()->cloneTree(true)};
        AstNodeExpr* const disableExprp = propp->disablep();

        const bool deferClock = disableExprp && !VN_IS(disableExprp, Const);

        // NFA lowering clones repeated operands and may hoist them into an
        // always_comb block. Resolve implicit sampled-value clocks first, while
        // the enclosing assertion clock is still available.
        {
            VL_RESTORER(m_sampledValueClockp);
            m_sampledValueClockp = senTreep;
            iterate(propp->propp());
            // The final block clones the action block, so resolve its clocks while in scope
            if (AstAssert* const ap = VN_CAST(assertp, Assert)) {
                iterateAndNextNull(ap->failsp());
            }
        }

        FileLine* const flp = assertp->fileline();

        // Synthetic suffix history must advance with the NFA so it still holds the
        // previous sample when the remaining suffix operands are evaluated.
        if (deferClock) senTreep = m_loweringp->observedClockp(senTreep);
        SvaGraph graph;
        SvaNfaBuilder builder{graph,      m_modp,     senTreep,         m_propTempNames,
                              isCoverSeq, isSeqEvent, coverp != nullptr};

        const bool terminalAssert
            = VN_IS(assertp, Assert) && !negated && !parts.isFollowedBy
              && (!parts.hasImplication || canSplitImplicationPassActions(parts));
        AstNodeExpr* normalizedp = terminalAssert ? builder.fixedConjunctionp(seqBodyp) : nullptr;
        if (!normalizedp) normalizedp = builder.fixedCompoundPropertyp(seqBodyp);
        if (normalizedp) {
            seqBodyp->replaceWith(normalizedp);
            pushDeletep(seqBodyp);
            seqBodyp = normalizedp;
        }
        if (terminalAssert) {
            if (AstSThroughout* const throughp = VN_CAST(seqBodyp, SThroughout)) {
                graph.m_choice.propp = throughp;
                graph.m_choice.guardp = throughp->lhsp();
            } else if (VN_IS(seqBodyp, SOr) || VN_IS(seqBodyp, SAnd)) {
                graph.m_choice.propp = seqBodyp;
            }
        }
        const BuildResult result = buildAssertionGraph(builder, graph, seqBodyp, parts, flp);
        if (result.valid()) wireMatchAndMidSources(graph, result, flp);
        if (!result.valid()) {
            // Fall through to V3AssertPre for unsupported constructs; only
            // replace the body on real semantic errors. Any hoisted temps
            // from this attempt become orphan MODULETEMPs; V3Dead removes
            // them along with the dead always_comb driver.
            replaceBodyOnBuildError(flp, propp, result.errorEmitted);
            VL_DO_DANGLING(pushDeletep(senTreep), senTreep);
            return;
        }
        // After the build, so a construct the builder rejects reports itself.
        if (propertyControlp) {
            seqBodyp->v3warn(E_UNSUPPORTED,
                             "Unsupported: temporal property if/case with " << propertyControlp);
            replaceBodyOnBuildError(flp, propp, /*errorEmitted=*/true);
            VL_DO_DANGLING(pushDeletep(senTreep), senTreep);
            return;
        }
        AstAssert* const assertAssertp = VN_CAST(assertp, Assert);
        const bool countsActions
            = coverp || (assertAssertp && (assertAssertp->passsp() || negated));
        const bool splitImplicationPasssp = splitsImplicationPasssp(assertp, parts);
        const bool simpleAntecedent
            = !parts.hasImplication || canSplitImplicationPassActions(parts);
        const bool countAttempts
            = countsActions && !isSeqEvent && simpleAntecedent
              && (graph.m_choice.entryp || builder.countLinearAttempts(seqBodyp, negated));
        const bool hasFailAction
            = assertAssertp && (assertAssertp->failsp() || !assertAssertp->passsp());
        const bool countNegatedTemporalFails
            = hasFailAction && negated && !simpleAntecedent
              && builder.singleEndpointPerClock(parts.triggerExprp)
              && builder.countLinearAttempts(seqBodyp, true);
        const bool countMatches
            = countsMatches(assertp) || countAttempts || countNegatedTemporalFails;
        if (coverp && countMatches && !v3Global.opt.coverageUser()) {
            SvaNfaBuilder::freeUnlinkedCondp(result.finalCondp);
            VL_DO_DANGLING(pushDeletep(senTreep), senTreep);
            AstNode* const innerPropp = propp->propp();
            innerPropp->replaceWith(new AstConst{flp, AstConst::BitFalse{}});
            VL_DO_DANGLING(pushDeletep(innerPropp), innerPropp);
            return;
        }

        const bool needMatch = !countAttempts && assertAssertp && assertAssertp->passsp()
                               && (!parts.hasImplication || splitImplicationPasssp);

        // A terminal expiration and an earlier required step can reject different
        // starts on the same clock, including when only a failure action is present.
        const bool linearFailures
            = simpleAntecedent && builder.countLinearAttempts(seqBodyp, true);
        const bool needsThreadFailReplay
            = (hasFailAction && (!parts.hasImplication || (!negated && linearFailures)))
              || (countAttempts && negated);
        const bool countTerminalFail = needsThreadFailReplay && (countMatches || linearFailures);
        if (deferClock) {
            propp->sensesp()->unlinkFrBackWithNext()->deleteTree();
            propp->addSensesp(senTreep->sensesp()->cloneTree(true));
        }
        auto signals = m_loweringp->lower(
            assertp, graph, senTreep, result.finalCondp, disableExprp, needsThreadFailReplay,
            needsThreadFailReplay && (!negated || countAttempts), countMatches, countTerminalFail);
        AstNodeExpr* matchExprp = nullptr;
        AstNodeExpr* const outputExprp = m_loweringp->assembleResult(
            assertp, negated, result.finalCondp, signals, needMatch ? &matchExprp : nullptr);
        if (result.finalCondp && !result.finalCondp->backp()) pushDeletep(result.finalCondp);
        propp->sequenceLowered(true);
        if (countAttempts && negated) {
            std::swap(signals.matchCountp, signals.threadFailCountp);
            // A pending inner sequence with no rejection has no successful negated attempt.
            if (!signals.matchCountp) signals.matchCountp = new AstConst{flp, 0U};
        }
        if (countNegatedTemporalFails) {
            UASSERT_OBJ(!signals.threadFailCountp, assertp,
                        "Unexpected rejection count for negated consequent");
            signals.threadFailCountp = signals.matchCountp;
            signals.matchCountp = nullptr;
        }
        if (signals.threadFailCountp && !hasFailAction) {
            VL_DO_CLEAR(pushDeletep(signals.threadFailCountp), signals.threadFailCountp = nullptr);
        }
        finishDirective(assertp, parts, senTreep, outputExprp, matchExprp, signals.matchCountp,
                        signals.threadFailCountp);
        VL_DO_DANGLING(pushDeletep(senTreep), senTreep);

        UINFO(4, "NFA converted assertion at " << flp << endl);

        if (dumpGraphLevel() >= 6) graph.m_graph.dumpDotFilePrefixed("assert-nfa");
    }

    // VISITORS
    void visit(AstNodeModule* nodep) override {
        VL_RESTORER(m_modp);
        VL_RESTORER(m_loweringp);
        VL_RESTORER(m_staticModp);
        VL_RESTORER(m_defaultClockingp);
        VL_RESTORER(m_defaultDisablep);
        m_modp = nodep;
        if (!VN_IS(nodep, Class)) m_staticModp = nodep;
        // A class nested in a module is in the scope of the module's default clocking
        if (!VN_IS(nodep, Class)) m_defaultClockingp = nullptr;
        if (!VN_IS(nodep, Class) || nodep->defaultDisablep()) {
            m_defaultDisablep = nodep->defaultDisablep();
        }
        SvaNfaLowering lowering{nodep};
        m_loweringp = &lowering;
        iterateChildren(nodep);
        lowering.gateScopedStateReads();
    }
    void visit(AstClocking* nodep) override {
        if (nodep->isDefault() && !m_defaultClockingp) m_defaultClockingp = nodep;
        iterateChildren(nodep);
    }
    void visit(AstGenBlock* nodep) override {
        VL_RESTORER(m_defaultDisablep);
        m_defaultDisablep = nodep->defaultDisablep();
        iterateChildren(nodep);
    }
    void visit(AstDefaultDisable* nodep) override {}
    void visit(AstFell* nodep) override { visitSampledValue(nodep); }
    void visit(AstPast* nodep) override { visitSampledValue(nodep); }
    void visit(AstRose* nodep) override { visitSampledValue(nodep); }
    void visit(AstStable* nodep) override { visitSampledValue(nodep); }
    void visit(AstAssert* nodep) override { processAssertion(nodep); }
    void visit(AstCover* nodep) override { processAssertion(nodep); }
    void visit(AstRestrict* nodep) override {
        // Restrict property is ignored by simulators (IEEE 1800-2023 16.12.2).
        // Remove here so temporal SExpr don't leak to V3AssertPre.
        VL_DO_DANGLING(pushDeletep(nodep->unlinkFrBack()), nodep);
    }
    void visit(AstAssertIntrinsic* nodep) override {}
    void visit(AstNode* nodep) override { iterateChildren(nodep); }

public:
    explicit AssertNfaVisitor(AstNetlist* nodep) { iterate(nodep); }
};

//######################################################################
// Top entry point

void V3AssertNfa::assertNfaAll(AstNetlist* nodep) {
    UINFO(2, __FUNCTION__ << ":" << endl);
    { AssertNfaVisitor{nodep}; }
    V3Global::dumpCheckGlobalTree("assertnfa", 0, dumpTreeEitherLevel() >= 3);
}
