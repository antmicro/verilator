// -*- mode: C++; c-file-style: "cc-mode" -*-
//*************************************************************************
// DESCRIPTION: Verilator: Break always into sensitivity active domains
//
// Code available from: https://verilator.org
//
//*************************************************************************
//
// This program is free software; you can redistribute it and/or modify it
// under the terms of either the GNU Lesser General Public License Version 3
// or the Perl Artistic License Version 2.0.
// SPDX-FileCopyrightText: 2003-2026 Wilson Snyder
// SPDX-License-Identifier: LGPL-3.0-only OR Artistic-2.0
//
//*************************************************************************
// V3Active's Transformations:
//
// Note this can be called multiple times.
//   Create a IACTIVE(initial), SACTIVE(combo)
//      ALWAYS: Remove any-edges from sense list
//          If no POS/NEG in senselist, Fold into SACTIVE(combo)
//          Else fold into SACTIVE(sequent).
//          OPTIMIZE: When support async clocks, fold into that active if possible
//      INITIAL: Move into IACTIVE
//      WIRE: Move into SACTIVE(combo)
//
//*************************************************************************

#include "V3PchAstNoMT.h"  // VL_MT_DISABLED_CODE_UNIT

#include "V3Active.h"

#include "V3Cfg.h"
#include "V3Const.h"
#include "V3Graph.h"
#include "V3SharedTmps.h"
#include "V3StaticPrefix.h"
#include "V3Stats.h"
#include "V3Tristate.h"

#include <unordered_map>
#include <unordered_set>

VL_DEFINE_DEBUG_FUNCTIONS;

//***** See below for main transformation engine

//######################################################################

// Extend V3GraphVertex class for use in latch detection graph

class LatchDetectGraphVertex final : public V3GraphVertex {
    VL_RTTI_IMPL(LatchDetectGraphVertex, V3GraphVertex)
public:
    enum VertexType : uint8_t { VT_BLOCK, VT_BRANCH, VT_OUTPUT };

private:
    const string m_name;  // Only used for .dot file generation
    const VertexType m_type;  // Vertex type (BLOCK/BRANCH/OUTPUT)

    string typestr() const VL_MT_SAFE {  //   "
        switch (m_type) {
        case VT_BLOCK: return "(||)";  // basic block node
        case VT_BRANCH: return "(&&)";  // if/else branch mode
        case VT_OUTPUT: return "(out)";  // var assignment
        default: return "??";  // unknown
        }
    }

public:
    LatchDetectGraphVertex(V3Graph* graphp, const string& name, VertexType type = VT_BLOCK)
        : V3GraphVertex{graphp}
        , m_name{name}
        , m_type{type} {}
    string name() const override VL_MT_STABLE { return m_name + " " + typestr(); }
    string dotColor() const override { return user() ? "green" : "black"; }
    virtual int type() const { return m_type; }
};

//######################################################################
// Extend V3Graph class for use as a latch detection graph

class LatchDetectGraph final : public V3Graph {
protected:
    LatchDetectGraphVertex* m_curVertexp = nullptr;  // Current latch detection graph vertex
    std::vector<AstVarRef*> m_outputs;  // Vector of lvalues encountered on this pass

    static LatchDetectGraphVertex* castVertexp(void* vertexp) {
        return reinterpret_cast<LatchDetectGraphVertex*>(vertexp);
    }

    // Recursively traverse the graph to determine whether every control 'BLOCK' has an assignment
    // to the output we are currently analyzing (the output whose 'user() is set), if so return
    // true. Where a BLOCK contains a BRANCH, both the if and else sides of the branch must return
    // true for the BRANCH to evaluate to true. A BLOCK however needs only a single one of its
    // siblings to evaluate true in order to evaluate true itself. On output vertex only evaluates
    // true if it is the vertex we are analyzing on this check

    bool latchCheckInternal(LatchDetectGraphVertex* vertexp) {
        bool result = false;
        switch (vertexp->type()) {
        case LatchDetectGraphVertex::VT_OUTPUT:  // Base case
            result = vertexp->user();
            break;
        case LatchDetectGraphVertex::VT_BLOCK:  // (OR of potentially many siblings)
            // cppcheck-suppress constVariableReference
            for (V3GraphEdge& edge : vertexp->outEdges()) {
                if (latchCheckInternal(castVertexp(edge.top()))) {
                    result = true;
                    break;
                }
            }
            break;
        case LatchDetectGraphVertex::VT_BRANCH:  // (AND of both sibling)
                                                 // A BRANCH vertex always has exactly 2 siblings
            LatchDetectGraphVertex* const ifp = castVertexp(vertexp->outEdges().frontp()->top());
            LatchDetectGraphVertex* const elsp = castVertexp(vertexp->outEdges().backp()->top());
            result = latchCheckInternal(ifp) && latchCheckInternal(elsp);
            break;
        }
        vertexp->user(result);
        return result;
    }

public:
    LatchDetectGraph() { clear(); }
    ~LatchDetectGraph() override { clear(); }
    // ACCESSORS
    LatchDetectGraphVertex* currentp() { return m_curVertexp; }
    void currentp(LatchDetectGraphVertex* vertexp) { m_curVertexp = vertexp; }
    // METHODS
    void begin() {
        // Start a new if/else tracking graph
        m_curVertexp = new LatchDetectGraphVertex{this, "ROOT"};
    }
    // Clear out userp field of referenced outputs on destruction
    // (occurs at the end of each combinational always block)
    // cppcheck-suppress duplInheritedMember
    void clear() {
        m_outputs.clear();
        // Calling base class clear will unlink & delete all edges & vertices
        V3Graph::clear();
        m_curVertexp = nullptr;
    }
    // Add a new control path and connect it to its parent
    LatchDetectGraphVertex* addPathVertex(LatchDetectGraphVertex* parentp, const string& name,
                                          bool branch = false) {
        m_curVertexp = new LatchDetectGraphVertex{this, name,
                                                  branch ? LatchDetectGraphVertex::VT_BRANCH
                                                         : LatchDetectGraphVertex::VT_BLOCK};
        new V3GraphEdge{this, parentp, m_curVertexp, 1};
        return m_curVertexp;
    }
    // Add an infeasible control path (e.g. the absent else of a 'unique if' chain).  An output
    // vertex with user() set represents a path that assigns every output, which is what an
    // unreachable path must do.
    void addUnreachableVertex(LatchDetectGraphVertex* parentp) {
        LatchDetectGraphVertex* const vertexp
            = new LatchDetectGraphVertex{this, "UNREACHABLE", LatchDetectGraphVertex::VT_OUTPUT};
        vertexp->user(true);
        new V3GraphEdge{this, parentp, vertexp, 1};
    }
    // Add a new output variable vertex and store a pointer to it in the user1 field of the
    // variables AstNode
    LatchDetectGraphVertex* addOutputVertex(AstVarRef* nodep) {
        LatchDetectGraphVertex* const outVertexp
            = new LatchDetectGraphVertex{this, nodep->name(), LatchDetectGraphVertex::VT_OUTPUT};
        nodep->varp()->user1p(outVertexp);
        m_outputs.push_back(nodep);
        return outVertexp;
    }
    // Connect an output assignment to its parent control block
    void addAssignment(AstVarRef* nodep) {
        LatchDetectGraphVertex* outVertexp;
        if (!nodep->varp()->user1p()) {  // Not seen this output before
            outVertexp = addOutputVertex(nodep);
        } else {
            outVertexp = castVertexp(nodep->varp()->user1p());
        }
        new V3GraphEdge{this, m_curVertexp, outVertexp, 1};
    }
    // Run latchCheckInternal on each variable assigned by the always block to see if all control
    // paths make an assignment. Detected latches are flagged in the variables AstVar
    void latchCheck(AstNode* nodep, bool latch_expected) {
        bool latch_detected = false;
        for (const AstVarRef* const vrp : m_outputs) {
            LatchDetectGraphVertex* const vertp = castVertexp(vrp->varp()->user1p());
            vertp->user(true);  // Identify the output vertex we are checking paths _to_
            if (!latchCheckInternal(castVertexp(vertices().frontp()))) latch_detected = true;
            if (latch_detected && !latch_expected) {
                nodep->v3warn(
                    LATCH,
                    "Latch inferred for signal "
                        << vrp->prettyNameQ()
                        << " (not all control paths of combinational always assign a value)\n"
                        << nodep->warnMore()
                        << "... Suggest use of always_latch for intentional latches");
                if (dumpGraphLevel() >= 9) dumpDotFilePrefixed("latch_" + vrp->name());
            }
            vertp->user(false);  // Clear again (see above)
            vrp->varp()->isLatched(latch_detected);
        }
        // Should _all_ variables assigned in always_latch be latches? Probably, but this only
        // warns if none of them are
        if (latch_expected && !latch_detected)
            nodep->v3warn(NOLATCH, "No latches detected in always_latch block");
    }
};

//######################################################################
// Collect existing active names

class ActiveNamer final : public VNVisitor {
    // STATE
    AstScope* m_scopep = nullptr;  // Current scope to add statement to
    AstActive* m_sActivep = nullptr;  // For current scope, the Static active we're building
    AstActive* m_iActivep = nullptr;  // For current scope, the Initial active we're building
    AstActive* m_fActivep = nullptr;  // For current scope, the Final active we're building
    AstActive* m_cActivep = nullptr;  // For current scope, the Combo active we're building

    // Map from AstSenTree (equivalence) to the corresponding AstActive created.
    std::unordered_map<VNRef<AstSenTree>, AstActive*> m_activeMap;

    // METHODS
    void addActive(AstActive* nodep) {
        UASSERT_OBJ(m_scopep, nodep, "nullptr scope");
        m_scopep->addBlocksp(nodep);
    }

    // VISITORS
    void visit(AstScope* nodep) override {
        m_scopep = nodep;
        m_sActivep = nullptr;
        m_iActivep = nullptr;
        m_fActivep = nullptr;
        m_cActivep = nullptr;
        m_activeMap.clear();
        iterateChildren(nodep);
        // Don't clear scopep, the namer persists beyond this visit
    }
    void visit(AstSenTree* nodep) override {
        // Simplify sensitivity list
        VL_DO_DANGLING(V3Const::constifyExpensiveEdit(nodep), nodep);
    }
    //--------------------
    void visit(AstNodeStmt*) override {}  // Accelerate
    void visit(AstNode* nodep) override { iterateChildren(nodep); }

    // Specialized below for the special sensitivity classes
    template <typename T_SenItemKind>
    AstActive*& getSpecialActive();

public:
    // METHODS
    AstScope* scopep() { return m_scopep; }

    // Make a new AstActive sensitive to the given sentree and return it
    AstActive* makeActive(FileLine* const fl, AstSenTree* const senTreep) {
        AstActive* const activep = new AstActive{fl, "", senTreep};
        activep->senTreeStorep(activep->sentreep());
        addActive(activep);
        return activep;
    }

    // Make a new AstActive sensitive to the given special sensitivity class and return it
    template <typename T_SenItemKind>
    AstActive* makeSpecialActive(FileLine* const fl) {
        AstSenTree* const senTreep = new AstSenTree{fl, new AstSenItem{fl, T_SenItemKind{}}};
        return makeActive(fl, senTreep);
    }

    // Return an AstActive sensitive to the given special sensitivity class (possibly pre-created)
    template <typename T_SenItemKind>
    AstActive* getSpecialActive(FileLine* fl) {
        AstActive*& cachep = getSpecialActive<T_SenItemKind>();
        if (!cachep) cachep = makeSpecialActive<T_SenItemKind>(fl);
        return cachep;
    }

    // Return an AstActive that is sensitive to a SenTree equivalent to the given sentreep.
    AstActive* getActive(FileLine* fl, AstSenTree* sentreep) {
        UASSERT(sentreep, "Must be non-null");

        auto it = m_activeMap.find(*sentreep);
        // If found matching AstActive, return it
        if (it != m_activeMap.end()) return it->second;

        // No such AstActive yet, creat it, and add to map.
        AstSenTree* const newsenp = sentreep->cloneTree(false);
        AstActive* const activep = new AstActive{fl, "sequent", newsenp};
        activep->senTreeStorep(activep->sentreep());
        addActive(activep);
        m_activeMap.emplace(*newsenp, activep);
        return activep;
    }

    // CONSTRUCTORS
    ActiveNamer() = default;
    ~ActiveNamer() override = default;
    void main(AstScope* nodep) { iterate(nodep); }
};

template <>
AstActive*& ActiveNamer::getSpecialActive<AstSenItem::Static>() {
    return m_sActivep;
}
template <>
AstActive*& ActiveNamer::getSpecialActive<AstSenItem::Initial>() {
    return m_iActivep;
}
template <>
AstActive*& ActiveNamer::getSpecialActive<AstSenItem::Final>() {
    return m_fActivep;
}
template <>
AstActive*& ActiveNamer::getSpecialActive<AstSenItem::Combo>() {
    return m_cActivep;
}

//######################################################################
// Latch checking visitor

class ActiveLatchCheckVisitor final : public VNVisitorConst {
    // NODE STATE
    // Input:
    //  AstVar::user1p // V2LatchGraphVertex* The vertex handling this node
    const VNUser1InUse m_inuser1;
    // STATE
    LatchDetectGraph m_graph;  // Graph used to detect latches in combo always
    bool m_uniqueIfChain = false;  // Traversing the else-if chain of a 'unique if'
    // VISITORS
    void visit(AstVarRef* nodep) override {
        const AstVar* const varp = nodep->varp();
        if (nodep->access().isWriteOrRW() && varp->isSignal() && !varp->isUsedLoopIdx()
            && !varp->isFuncLocalSticky() && !varp->lifetime().isAutomatic()) {
            m_graph.addAssignment(nodep);
        }
    }
    void visit(AstIf* nodep) override {
        if (nodep->isBoundsCheck()) {
            iterateChildrenConst(nodep);
            return;
        }

        // IEEE 1800-2023 12.4.2 requires a violation report if a 'unique if' has no matching
        // condition and no explicit else.  Treat that missing else as unreachable for latch
        // detection, consistent with the V3Assert check; 'unique0 if' permits no match and
        // therefore still has a potentially latching path.
        // Note: 'priority if' is omitted because V3Assert does not currently lower it to a
        // runtime check, so suppressing LATCH would hide a latch without a diagnostic.
        const bool exhaustive = m_uniqueIfChain || nodep->uniquePragma();

        LatchDetectGraphVertex* const parentp = m_graph.currentp();
        LatchDetectGraphVertex* const branchp = m_graph.addPathVertex(parentp, "BRANCH", true);

        m_graph.addPathVertex(branchp, "IF");
        {
            VL_RESTORER(m_uniqueIfChain);
            m_uniqueIfChain = false;
            iterateAndNextConstNull(nodep->thensp());
        }

        if (exhaustive && !nodep->elsesp()) {
            m_graph.addUnreachableVertex(branchp);
        } else {
            m_graph.addPathVertex(branchp, "ELSE");
            VL_RESTORER(m_uniqueIfChain);
            m_uniqueIfChain = exhaustive && VN_IS(nodep->elsesp(), If);
            iterateAndNextConstNull(nodep->elsesp());
        }
        m_graph.currentp(parentp);
    }
    //--------------------
    void visit(AstNode* nodep) override { iterateChildrenConst(nodep); }

public:
    // CONSTRUCTORS
    ActiveLatchCheckVisitor(AstNode* nodep, bool expectLatch) {
        m_graph.begin();
        iterateConst(nodep);
        m_graph.latchCheck(nodep, expectLatch);
    }
    ~ActiveLatchCheckVisitor() override = default;
};

//######################################################################
// Replace unsupported non-blocking assignments with blocking assignments

class ActiveDlyVisitor final : public VNVisitor {
public:
    enum CheckType : uint8_t { CT_COMB, CT_LATCH, CT_FINAL };

private:
    // MEMBERS
    const CheckType m_check;  // Process type we are checking

    // METHODS
    void warnNonBlocking(AstNode* nodep, const char* what, const char* nbOp, const char* bOp) {
        const bool inFinal = m_check == CT_FINAL;
        const bool inLatch = m_check == CT_LATCH;
        nodep->v3warnCode(inFinal   ? V3ErrorCode::FINALDLY
                          : inLatch ? V3ErrorCode::LATCHDLY
                                    : V3ErrorCode::COMBDLY,
                          "Non-blocking " << what << " '" << nbOp << "' in "
                                          << (inFinal   ? "final block"
                                              : inLatch ? "always_latch"
                                                        : "combinational logic")
                                          << '\n'
                                          << nodep->warnMore()
                                          << "... This will be executed as a blocking " << what
                                          << " '" << bOp << "'!");
    }

    // VISITORS
    void visit(AstAssignDly* nodep) override {
        warnNonBlocking(nodep, "assignment", "<=", "=");

        // Convert to blocking assignment
        nodep->replaceWith(new AstAssign{
            nodep->fileline(),  //
            nodep->lhsp()->unlinkFrBack(),  //
            nodep->rhsp()->unlinkFrBack(),  //
            nodep->timingControlp() ? nodep->timingControlp()->unlinkFrBack() : nullptr});
        VL_DO_DANGLING(nodep->deleteTree(), nodep);
    }
    void visit(AstFireEvent* nodep) override {
        if (!nodep->isDelayed()) return;
        warnNonBlocking(nodep, "event trigger", "->>", "->");

        // Convert to blocking event trigger
        nodep->replaceWith(new AstFireEvent{
            nodep->fileline(), nodep->operandp()->unlinkFrBack(), false,
            nodep->timingControlp() ? nodep->timingControlp()->unlinkFrBack() : nullptr});
        VL_DO_DANGLING(nodep->deleteTree(), nodep);
    }

    //--------------------
    void visit(AstNode* nodep) override { iterateChildren(nodep); }

public:
    // CONSTRUCTORS
    ActiveDlyVisitor(AstNode* nodep, CheckType check)
        : m_check{check} {
        iterate(nodep);
    }
    ~ActiveDlyVisitor() override = default;
};

//######################################################################
// Whether the contents of an always procedure allow a combinational process

static bool hasCompetingWriter(const AstVarRef* refp) {
    const AstVarScope* const vscp = refp->varScopep();
    return refp->access().isWriteOrRW() && vscp && vscp->user3p() == vscp;
}

class ActiveCanBeCombVisitor final : public VNVisitorConst {
    // STATE
    bool m_canBeComb = true;  // Whether the contents allow a combinational process
    std::unordered_set<VNRef<const AstNodeExpr>>
        m_sensedExprs;  // Nontrivial expressions in the sensitivity list
    std::unordered_set<const AstVarScope*>
        m_unmatchedReads;  // Variables read outside a matched sensitivity expression
    bool m_readsSensedExpr = false;  // The process reads a complete sensitivity expression
    bool m_noExtRead = true;  // Whether it reads nothing but refrerenced vars, e.g. no $time

    // VISITORS
    void visit(AstVarRef* nodep) override {
        if (hasCompetingWriter(nodep)) m_canBeComb = false;
        if (!m_sensedExprs.empty() && nodep->access().isReadOrRW()) {
            m_unmatchedReads.insert(nodep->varScopep());
        }
    }
    void visit(AstAssignDly*) override { m_canBeComb = false; }
    void visit(AstFireEvent*) override { m_canBeComb = false; }
    void visit(AstAssignForce*) override { m_canBeComb = false; }
    void visit(AstRelease*) override { m_canBeComb = false; }
    void visit(AstAssignCont*) override { m_canBeComb = false; }
    void visit(AstDeassign*) override { m_canBeComb = false; }
    void visit(AstFork*) override { m_canBeComb = false; }
    void visit(AstNode* nodep) override {
        if (!m_canBeComb) return;  // Accelerate, nothing left to find
        if (!nodep->isPure() || nodep->isTimingControl()) {
            m_canBeComb = false;
            return;
        }
        if (!m_sensedExprs.empty()) {
            if (const AstNodeExpr* const exprp = VN_CAST(nodep, NodeExpr)) {
                if (m_sensedExprs.count(*exprp)) {
                    m_readsSensedExpr = true;
                    return;
                }
            }
        }
        if (!nodep->isPredictOptimizable()) m_noExtRead = false;
        iterateChildrenConst(nodep);
    }

public:
    // CONSTRUCTORS
    explicit ActiveCanBeCombVisitor(AstAlways* nodep) {
        for (const AstSenItem* const itemp : nodep->sentreep()->sensespList()) {
            if (!VN_IS(itemp->sensp(), VarRef) && !VN_IS(itemp->sensp(), Const)) {
                m_sensedExprs.emplace(*itemp->sensp());
            }
        }
        iterateAndNextConstNull(nodep->stmtsp());
    }
    bool readsSensedExpr() const { return m_readsSensedExpr; }
    bool readsSeparately(const AstVarScope* vscp) const {
        return m_sensedExprs.empty() || m_unmatchedReads.count(vscp);
    }
    ~ActiveCanBeCombVisitor() override = default;

    // ACCESSORS
    bool canBeComb() const { return m_canBeComb; }
    bool noExtRead() const { return m_noExtRead; }
};

//######################################################################
// Active class functions

class ActiveVisitor final : public VNVisitor {
    // NODE STATE
    //  Entire netlist:
    //   AstNode::user2()               bool: Block whose writes are in m_written
    const VNUser2InUse m_user2InUse;
    //  Each call to canBeComb
    //   AstVarScope::user1()           bool: This VarScope is referenced in the sensitivity list
    //  Each call to V3Const::constify
    //   AstNode::user4()               Used by V3Const::constify, called by ActiveNamer

    //  AstVarScope::user3p()          Sole writing block, or the VarScope for multiple writers
    const VNUser3InUse m_user3InUse;

    // STATE
    ActiveNamer m_namer;  // Tracking of active names
    // Flags that record whether a stored sensitivity input has changed.
    V3SharedTmps m_observerFlags{"__VobservedEvent", VVarType::MODULETEMP};
    // The flag shared by procedures waiting on the same event.
    std::unordered_map<AstActive*, AstVarScope*> m_observed;
    // Per-bit history for single inputs with a known initial zero.
    std::unordered_map<const AstVarScope*, AstVarScope*> m_seenNonzero;
    // Four-state storage written to a known value by the leading statements of an initial block.
    std::unordered_set<const AstVarScope*> m_initialChanges;
    std::unordered_map<const AstVarScope*, const AstVarScope*> m_writeSource;
    std::unordered_map<const AstVarScope*, AstVarScope*> m_writtenFlag;
    using ArrayElement = std::pair<const AstVarScope*, int>;
    std::map<ArrayElement, const AstNode*> m_elementWriters;  // Sole writer of each fixed element
    VDouble0 m_statComb;  // Number of always procedures made combinational
    // The blocks writing each variable, until mayChange adds their writes to m_written
    std::unordered_map<AstVarScope*, std::vector<AstNode*>> m_writerps;
    // Grains of each variable the analysed blocks might write
    std::unordered_map<AstVarScope*, VIntervalSet<uint64_t>> m_written;

    // METHODS
    // Whether the given grains of the variable might change during simulation
    bool mayChange(AstVarScope* vscp, const VIntervalSet<uint64_t>& grains) {
        const AstVar* const varp = vscp->varp();
        // Constants, and X randomization temporaries set once at initialization
        if (varp->valuep() || varp->isXTemp()) return false;
        // Written from outside the design, or through a virtual interface
        if ((varp->isPrimaryIO() && varp->isNonOutput()) || varp->isSigUserRWPublic()
            || varp->isForceable() || VN_IS(vscp->scopep()->modp(), Iface)) {
            return true;
        }
        // Otherwise only if some block might write them. Each block is analysed once, for all
        // the variables it writes.
        const auto writersIt = m_writerps.find(vscp);
        if (writersIt != m_writerps.end()) {
            for (AstNode* const blockp : writersIt->second) {
                if (blockp->user2SetOnce()) continue;
                const V3StaticPrefix prefixes{blockp};
                for (const auto& pair : prefixes.varRefs()) {
                    VIntervalSet<uint64_t>& written = m_written[pair.first];
                    written.add(pair.second.m_mayWr);
                    written.add(pair.second.m_mayRw);
                }
            }
            m_writerps.erase(writersIt);
        }
        return !(grains.minus(m_written[vscp]) == grains);
    }

    // Whether an 'always' procedure can be turned into a combinational process
    bool canBeComb(AstAlways* nodep) {
        const VNUser1InUse user1InUse;
        size_t nSenVscps = 0;  // Number of distinct variables in the sensitivity list
        for (const AstSenItem* const senItemp : nodep->sentreep()->sensespList()) {
            UASSERT_OBJ(senItemp->sensp(), senItemp, "Sensitivity without an expression");
            // Only a process sensitive to value changes alone can be combinational
            if (senItemp->edgeType() != VEdgeType::ET_CHANGED || senItemp->condp()
                || !senItemp->sensp()->isPure())
                return false;
            if (const AstVarRef* const refp = VN_CAST(senItemp->sensp(), VarRef)) {
                if (!refp->varScopep()->user1SetOnce()) ++nSenVscps;
            } else if (!VN_IS(senItemp->sensp(), Const)) {
                ++nSenVscps;
            }
        }
        const ActiveCanBeCombVisitor contents{nodep};
        if (!contents.canBeComb()) return false;
        // The variables the process might read before writing them must be in its sensitivity
        // list, unless the grains read never change. Only then does a combinational process run
        // on every change that matters.
        const std::unique_ptr<CfgGraph> cfgp = CfgGraph::build(nodep->stmtsp());
        size_t nLiveSenVscps = 0;
        for (const auto& pair : V3Cfg::liveVarScopes(*cfgp)) {
            if (pair.first->user1()) {
                ++nLiveSenVscps;
                continue;
            }
            if (contents.readsSeparately(pair.first) && mayChange(pair.first, pair.second))
                return false;
        }
        // A change of a variable in the list that the process does not read also runs it. That
        // only matters if it reads something other than referenced variables, e.g. $time.
        if (nSenVscps && !nLiveSenVscps && !contents.readsSensedExpr()) return false;
        return nLiveSenVscps == nSenVscps || contents.noExtRead();
    }

    template <typename T>
    void moveUnderSpecial(AstNodeProcedure* nodep) {
        AstActive* const wantactivep = m_namer.getSpecialActive<T>(nodep->fileline());
        nodep->unlinkFrBack();
        wantactivep->addProcsp(nodep);
    }

    // A private container written only by this unsuspended process cannot wake the
    // process while it is waiting. Avoid sampling the entire container on every tick.
    void removeLocalContainerEvents(AstAlways* nodep, AstSenTree* treep) {
        std::vector<AstSenItem*> localps;
        for (AstSenItem* const itemp : treep->sensespList()) {
            const AstVarRef* const refp = VN_CAST(itemp->sensp(), VarRef);
            if (!refp || itemp->edgeType() != VEdgeType::ET_CHANGED || itemp->condp()) continue;
            const AstNodeDType* const dtp = refp->dtypep()->skipRefp();
            if (!VN_IS(dtp, AssocArrayDType) && !VN_IS(dtp, DynArrayDType)
                && !VN_IS(dtp, QueueDType))
                continue;
            const AstVar* const varp = refp->varp();
            const AstVarScope* const vscp = refp->varScopep();
            if (vscp->user3p() == nodep && !varp->isIO() && !varp->isSigPublic()
                && !varp->isSigUserRWPublic() && !varp->isForced()
                && !VN_IS(vscp->scopep()->modp(), Iface)) {
                localps.push_back(itemp);
            }
        }
        if (localps.empty() || nodep->exists([](const AstNode* np) {
                return np->isTimingControl() || VN_IS(np, AssignDly) || VN_IS(np, Fork);
            }))
            return;
        for (AstSenItem* const itemp : localps) pushDeletep(itemp->unlinkFrBack());
    }

    static bool hasStoredInput(const AstSenTree* treep) {
        return treep->exists([](const AstVarRef* refp) {
            const AstVar* const varp = refp->varp();
            return !varp->isNetOrImplicitInout() && !varp->isPlainOutputNet()
                   && !(varp->varType().isPort() && varp->declDirection() == VDirection::INPUT);
        });
    }

    static bool startsAtZero(const AstVarRef* refp) {
        const AstVar* const varp = refp->varp();
        const AstNode* const writerp = refp->varScopep()->user3p();
        const AstNodeDType* const dtp = varp->dtypep()->skipRefp();
        return !varp->isIO() && !varp->isSigPublic() && !varp->isNet() && !varp->valuep()
               && dtp->isIntegralOrPacked() && !dtp->isFourstate() && !dtp->mimicsFourstate()
               && (!writerp || VN_IS(writerp, Always) || VN_IS(writerp, Initial));
    }

    static bool initiallyZero(const AstNodeExpr* exprp) {
        if (const AstVarRef* const refp = VN_CAST(exprp, VarRef)) return startsAtZero(refp);
        if (const AstConst* const cp = VN_CAST(exprp, Const)) return cp->num().isEqZero();
        if (const AstNodeBiop* const bp = VN_CAST(exprp, NodeBiop)) {
            if (VN_IS(bp, And)) return initiallyZero(bp->lhsp()) || initiallyZero(bp->rhsp());
            if (VN_IS(bp, Or) || VN_IS(bp, Xor) || VN_IS(bp, Add) || VN_IS(bp, Sub))
                return initiallyZero(bp->lhsp()) && initiallyZero(bp->rhsp());
        }
        if (VN_IS(exprp, RedXor) || VN_IS(exprp, RedOr) || VN_IS(exprp, Extend)
            || VN_IS(exprp, ExtendS))
            return initiallyZero(VN_AS(exprp, NodeUniop)->lhsp());
        return false;
    }

    bool guardZeroInitializedBit(AstAssign* assignp, const AstSenTree* treep) {
        const AstSenItem* const senp = treep->sensesp();
        if (!senp || senp->nextp() || senp->edgeType() != VEdgeType::ET_CHANGED || senp->condp())
            return false;
        const AstVarRef* const srcp = VN_CAST(senp->sensp(), VarRef);
        if (!srcp || srcp->width() != 1 || !startsAtZero(srcp)) return false;
        FileLine* const flp = assignp->fileline();
        AstVarScope*& flagp = m_seenNonzero[srcp->varScopep()];
        if (!flagp) {
            flagp = m_observerFlags.make(flp, m_namer.scopep(), 1);
            // Record whether the bit has ever left its initial zero. At a later
            // zero the stored flag distinguishes the return from the initial state.
            flagp->varp()->setIgnoreSchedWrite();
            const auto writeFlag = [&](AstNodeExpr* valuep) {
                return new AstAssign{flp, new AstVarRef{flp, flagp, VAccess::WRITE}, valuep};
            };
            m_namer.getSpecialActive<AstSenItem::Static>(flp)->addProcsp(
                new AstInitialStatic{flp, writeFlag(new AstConst{flp, AstConst::BitFalse{}})});
            m_namer.getSpecialActive<AstSenItem::Combo>(flp)->addProcsp(new AstAlways{
                flp, VAlwaysKwd::ALWAYS, nullptr,
                writeFlag(new AstOr{flp, new AstVarRef{flp, flagp, VAccess::READ},
                                    new AstVarRef{flp, srcp->varScopep(), VAccess::READ}})});
        }
        // Include the current bit so the consumer works in either evaluation order.
        AstNodeExpr* const enabledp
            = new AstOr{flp, new AstVarRef{flp, flagp, VAccess::READ},
                        new AstVarRef{flp, srcp->varScopep(), VAccess::READ}};
        AstNodeExpr* const rhsp = assignp->rhsp()->unlinkFrBack();
        assignp->rhsp(new AstCond{flp, enabledp, rhsp,
                                  new AstConst{flp, AstConst::WidthedValue{}, rhsp->width(), 0}});
        return true;
    }

    // A full value change from X to a known constant also changes each in-range slice.
    static const AstVarRef* startupSource(const AstNodeExpr* exprp) {
        if (const AstSel* const selp = VN_CAST(exprp, Sel)) {
            if (!VN_IS(selp->lsbp(), Const) || selp->lsbConst() < 0
                || selp->widthConst() > selp->fromp()->width()
                || selp->lsbConst() > selp->fromp()->width() - selp->widthConst()) {
                return nullptr;
            }
            exprp = selp->fromp();
        }
        return VN_CAST(exprp, VarRef);
    }

    // Classify the first effective write: holding the old value leaves
    // startup unobserved, a known value creates a change, and an opaque write
    // prevents later writes from manufacturing a startup transition.
    static AstNodeExpr* firstWriteKind(AstNodeExpr* valuep, const AstVarScope* sourcep) {
        FileLine* const flp = valuep->fileline();
        AstCond* const cp = VN_CAST(valuep, Cond);
        if (cp && cp->condp()->isPure() && !cp->condp()->dtypep()->skipRefp()->isFourstate()
            && !cp->condp()->dtypep()->skipRefp()->mimicsFourstate()) {
            AstNodeExpr* const lhs = firstWriteKind(cp->thenp(), sourcep);
            AstNodeExpr* const rhs = firstWriteKind(cp->elsep(), sourcep);
            if (lhs->sameTree(rhs)) {
                rhs->deleteTree();
                return lhs;
            }
            return new AstCond{flp, cp->condp()->cloneTreePure(false), lhs, rhs};
        }
        const AstVarRef* const refp = VN_CAST(valuep, VarRef);
        const AstConst* const cvp = VN_CAST(valuep, Const);
        const auto* const dtp = valuep->dtypep()->skipRefp();
        const bool known
            = cvp ? !cvp->num().isFourState() : !dtp->isFourstate() && !dtp->mimicsFourstate();
        const unsigned kind = refp && refp->varScopep() == sourcep ? 0 : known ? 1 : 2;
        return new AstConst{flp, AstConst::WidthedValue{}, 2, kind};
    }

    static AstNodeExpr* firstWriteKind(AstNodeAssign* ap, const AstVarScope* sourcep) {
        using Literal = AstNodeAssign::WriteLiteral;
        if (ap->writeLiteral() == Literal::OTHER) return firstWriteKind(ap->rhsp(), sourcep);
        // Initial storage already contains X. A partially unknown write requires
        // per-bit evidence before it can establish a change for every slice.
        const unsigned kind = ap->writeLiteral() == Literal::ALL_X ? 0 : 2;
        return new AstConst{ap->fileline(), AstConst::WidthedValue{}, 2, kind};
    }

    static bool mayEstablish(const AstNodeExpr* kindp) {
        if (const AstCond* const condp = VN_CAST(kindp, Cond))
            return mayEstablish(condp->thenp()) || mayEstablish(condp->elsep());
        return VN_AS(kindp, Const)->num().isEqOne();
    }

    // A two-state simulation value can already equal the first value written
    // to four-state storage. Keep the write itself observable in that case.
    AstNodeExpr* observedEnable(AstAlways* nodep, const AstSenTree* treep,
                                AstVarScope* observedp) {
        FileLine* const flp = nodep->fileline();
        AstNodeExpr* enablep = new AstVarRef{flp, observedp, VAccess::READ};
        std::unordered_set<const AstVarScope*> sources;
        for (const AstSenItem* const itemp : treep->sensespList()) {
            if (itemp->edgeType() != VEdgeType::ET_CHANGED || itemp->condp()) continue;
            const AstVarRef* const refp = startupSource(itemp->sensp());
            if (!refp) continue;
            const auto sourceIt = m_writeSource.find(refp->varScopep());
            if (sourceIt == m_writeSource.end() || !sources.insert(sourceIt->second).second)
                continue;
            // A combinational process cannot start itself by assigning one of its own inputs.
            if (sourceIt->second->user3p() == nodep) continue;
            const auto flagIt = m_writtenFlag.find(sourceIt->second);
            if (flagIt == m_writtenFlag.end()) continue;
            auto* const knownp = new AstEq{flp, new AstVarRef{flp, flagIt->second, VAccess::READ},
                                           new AstConst{flp, AstConst::WidthedValue{}, 2, 1}};
            enablep = new AstOr{flp, enablep, knownp};
        }
        return enablep;
    }

    static bool isPrimaryInputNet(const AstVar* varp) {
        return varp->isPrimaryIO() && varp->declDirection().isInput()
               && (varp->isNetOrImplicitInout() || varp->varType().isPort());
    }

    static const AstVarRef* elementRefp(const AstArraySel* selp) {
        if (!selp) return nullptr;
        const AstConst* const indexp = VN_CAST(selp->bitp(), Const);
        if (!indexp || indexp->num().isFourState()) return nullptr;
        const AstVarRef* const refp = VN_CAST(selp->fromp(), VarRef);
        if (!refp || refp->varp()->isForced() || refp->varp()->isSigUserRWPublic()
            || refp->varp()->valuep())
            return nullptr;
        return refp;
    }

    const AstNode* elementWriter(const ArrayElement& element) const {
        const auto it = m_elementWriters.find(element);
        return it == m_elementWriters.end() ? nullptr : it->second;
    }

    bool drivenByInputNets(AstAlways* nodep) const {
        if (m_elementWriters.empty()) return false;
        // Locally assigned temporaries and elements wired to input nets add no
        // independent source of stored values to this implicit sensitivity list.
        std::set<const AstVarScope*> assigned;
        std::set<ArrayElement> elements;
        bool readsInputElement = false;
        for (AstNodeStmt* const stmtp : nodep->stmtspList()) {
            const AstAssign* const assignp = VN_CAST(stmtp, Assign);
            if (!assignp || assignp->timingControlp() || !assignp->rhsp()->isPure()) return false;
            if (assignp->rhsp()->exists([&](const AstVarRef* refp) {
                    if (!refp->access().isReadOnly()) return true;
                    const AstVarScope* const vscp = refp->varScopep();
                    if (assigned.count(vscp) || isPrimaryInputNet(refp->varp())) return false;
                    const AstArraySel* const selp = VN_CAST(refp->backp(), ArraySel);
                    if (elementRefp(selp) != refp) return true;
                    const ArrayElement element{vscp, selp->bitConst()};
                    if (elements.count(element)) return false;
                    const AstAlways* const ownerp = VN_CAST(elementWriter(element), Always);
                    if (!ownerp || ownerp->keyword() != VAlwaysKwd::CONT_ASSIGN) return true;
                    const AstAssignW* const drivep = VN_CAST(ownerp->stmtsp(), AssignW);
                    if (!drivep || drivep->nextp() || drivep->timingControlp()
                        || !VN_IS(drivep->lhsp(), ArraySel))
                        return true;
                    const AstVarRef* const fromp = startupSource(drivep->rhsp());
                    if (!fromp || !isPrimaryInputNet(fromp->varp())) return true;
                    readsInputElement = true;
                    return false;
                }))
                return false;
            if (const AstVarRef* const refp = VN_CAST(assignp->lhsp(), VarRef)) {
                if (refp->varScopep()->user3p() != nodep || refp->varp()->isForced()
                    || refp->varp()->isSigUserRWPublic() || refp->varp()->valuep())
                    return false;
                assigned.insert(refp->varScopep());
            } else {
                const AstArraySel* const selp = VN_CAST(assignp->lhsp(), ArraySel);
                const AstVarRef* const basep = elementRefp(selp);
                if (!basep) return false;
                const ArrayElement element{basep->varScopep(), selp->bitConst()};
                if (elementWriter(element) != nodep) return false;
                elements.insert(element);
            }
        }
        return readsInputElement;
    }

    void guardFirstEvaluation(AstAlways* nodep, AstSenTree* treep, bool disjoint = false) {
        if (!hasStoredInput(treep)) return;
        for (const AstSenItem* const itemp : treep->sensespList()) {
            const AstVarRef* const refp = startupSource(itemp->sensp());
            if (refp && itemp->edgeType() == VEdgeType::ET_CHANGED && !itemp->condp()
                && m_initialChanges.count(refp->varScopep())) {
                return;
            }
        }
        // A pure single assignment may start evaluating immediately if its
        // initial result already equals its destination's declared value.
        if (AstAssign* const assignp = VN_CAST(nodep->stmtsp(), Assign)) {
            const AstVarRef* const destp = VN_CAST(assignp->lhsp(), VarRef);
            if (!assignp->nextp() && destp && startsAtZero(destp)
                && (initiallyZero(assignp->rhsp()) || guardZeroInitializedBit(assignp, treep))) {
                return;
            }
        }
        FileLine* const flp = nodep->fileline();
        AstActive* const activep = m_namer.getActive(flp, treep);
        AstVarScope*& flagp = m_observed[activep];
        if (!flagp) {
            flagp = m_observerFlags.make(flp, m_namer.scopep(), 1);
            const auto writeFlag = [&](bool value) {
                return new AstAssign{
                    flp, new AstVarRef{flp, flagp, VAccess::WRITE},
                    new AstConst{flp, AstConst::WidthedValue{}, 1, static_cast<uint32_t>(value)}};
            };
            m_namer.getSpecialActive<AstSenItem::Static>(flp)->addProcsp(
                new AstInitialStatic{flp, writeFlag(false)});
            activep->addProcsp(new AstAlways{flp, VAlwaysKwd::ALWAYS, nullptr, writeFlag(true)});
        }
        // Independent, whole-variable assignments can remain continuous dataflow.
        // Before the first input event, select their original stored values.
        bool guardAssignments = disjoint;
        if (!disjoint && nodep->stmtsp()->nextp()) {
            bool simple = true;
            bool feedsSensitivity = false;
            for (const AstNodeStmt* const stmtp : nodep->stmtspList()) {
                const AstAssign* const assignp = VN_CAST(stmtp, Assign);
                const AstVarRef* const destp
                    = assignp ? VN_CAST(assignp->lhsp(), VarRef) : nullptr;
                if (!destp || !destp->dtypep()->skipRefp()->isIntegralOrPacked()
                    || destp->varp()->isIO() || destp->varp()->isSigPublic()
                    || destp->varp()->isForced() || destp->varScopep()->user3p() != nodep) {
                    simple = false;
                    break;
                }
                if (!feedsSensitivity) {
                    feedsSensitivity = treep->exists([&](const AstVarRef* refp) {
                        return refp->varScopep() == destp->varScopep();
                    });
                }
            }
            guardAssignments = simple && feedsSensitivity;
        }
        const auto initialValuep = [&](AstNodeExpr* lhsp) {
            AstNodeExpr* const originalp = lhsp->cloneTree(false);
            originalp->foreach([](AstVarRef* refp) { refp->access(VAccess::READ); });
            AstVarScope* const heldp = m_observerFlags.make(flp, m_namer.scopep(), lhsp->dtypep());
            m_namer.getSpecialActive<AstSenItem::Initial>(flp)->addProcsp(new AstInitial{
                flp, new AstAssign{flp, new AstVarRef{flp, heldp, VAccess::WRITE}, originalp}});
            return new AstVarRef{flp, heldp, VAccess::READ};
        };
        if (guardAssignments) {
            // Capture the original element value before evaluating the dataflow.
            // A quiet input leaves every procedural destination at its startup value.
            for (AstNodeStmt* const stmtp : nodep->stmtspList()) {
                AstAssign* const assignp = VN_AS(stmtp, Assign);
                assignp->rhsp(new AstCond{flp, observedEnable(nodep, treep, flagp),
                                          assignp->rhsp()->unlinkFrBack(),
                                          initialValuep(assignp->lhsp())});
            }
            return;
        }
        AstNodeStmt* heldsp = nullptr;
        // A conditional decoder may write several independent outputs. An empty else on
        // the startup guard makes them look latched and can introduce a false combinational
        // loop. A private output with one writer holds its initial value until the first event.
        // Leave branch-local compiler temporaries private to the original computation.
        if (VN_IS(nodep->stmtsp(), If)) {
            std::unordered_set<const AstVarScope*> seen;
            nodep->foreach([&](AstAssign* storep) {
                AstVarRef* const destp = VN_CAST(storep->lhsp(), VarRef);
                if (!destp || destp->varp()->isTemp() || storep->timingControlp()
                    || destp->varScopep()->user3p() != nodep
                    || !destp->dtypep()->skipRefp()->isIntegralOrPacked() || destp->varp()->isIO()
                    || destp->varp()->isSigPublic() || destp->varp()->isForced()
                    || destp->varp()->valuep() || !seen.insert(destp->varScopep()).second)
                    return;
                heldsp = AstNode::addNextNull(
                    heldsp, new AstAssign{flp, destp->cloneTree(false), initialValuep(destp)});
            });
        }
        nodep->addStmtsp(new AstIf{flp, observedEnable(nodep, treep, flagp),
                                   nodep->stmtsp()->unlinkFrBackWithNext(), heldsp});
    }

    // VISITORS
    void visit(AstScope* nodep) override {
        m_namer.main(nodep);  // Clear last scope's names, and collect this scope's existing names
        iterateChildren(nodep);
    }
    void visit(AstActive* nodep) override {
        // Actives are being formed, so we can ignore any already made
    }

    void visit(AstInitialStatic* nodep) override {  //
        moveUnderSpecial<AstSenItem::Static>(nodep);
    }
    void visit(AstInitial* nodep) override {  //
        moveUnderSpecial<AstSenItem::Initial>(nodep);
    }
    void visit(AstFinal* nodep) override {
        const ActiveDlyVisitor dlyvisitor{nodep, ActiveDlyVisitor::CT_FINAL};
        moveUnderSpecial<AstSenItem::Final>(nodep);
    }
    void visit(AstAlways* nodep) override {
        if (!nodep->stmtsp()) {  // Empty always. Remove it now.
            VL_DO_DANGLING(nodep->unlinkFrBack()->deleteTree(), nodep);
            return;
        }

        switch (nodep->keyword()) {
        case VAlwaysKwd::CONT_ASSIGN:
        case VAlwaysKwd::COVER_TOGGLE:  //
            moveUnderSpecial<AstSenItem::Combo>(nodep);
            return;
        case VAlwaysKwd::ALWAYS_COMB:
            moveUnderSpecial<AstSenItem::Combo>(nodep);
            ActiveDlyVisitor{nodep, ActiveDlyVisitor::CT_COMB};
            ActiveLatchCheckVisitor{nodep, false};
            return;
        case VAlwaysKwd::ALWAYS_LATCH:
            moveUnderSpecial<AstSenItem::Combo>(nodep);
            ActiveDlyVisitor{nodep, ActiveDlyVisitor::CT_LATCH};
            ActiveLatchCheckVisitor{nodep, true};
            return;
        case VAlwaysKwd::ALWAYS_STAR:
            if (AstSenTree* const sentreep = nodep->sentreep()) {
                removeLocalContainerEvents(nodep, sentreep);
                if (!sentreep->sensesp()) {
                    pushDeletep(nodep->unlinkFrBack());
                    return;
                }
                const bool competing = nodep->exists(
                    [](const AstVarRef* refp) { return hasCompetingWriter(refp); });
                const bool disjoint = competing && drivenByInputNets(nodep);
                if (!disjoint && (competing || (hasStoredInput(sentreep) && !canBeComb(nodep)))) {
                    m_namer.getActive(nodep->fileline(), sentreep)
                        ->addProcsp(nodep->unlinkFrBack());
                    VL_DO_DANGLING(pushDeletep(sentreep->unlinkFrBack()), sentreep);
                    return;
                }
                guardFirstEvaluation(nodep, sentreep, disjoint);
                VL_DO_DANGLING(pushDeletep(sentreep->unlinkFrBack()), sentreep);
            }
            moveUnderSpecial<AstSenItem::Combo>(nodep);
            ActiveDlyVisitor{nodep, ActiveDlyVisitor::CT_COMB};
            return;
        case VAlwaysKwd::ALWAYS_FF: {
            AstSenTree* const sentreep = nodep->sentreep();
            if (!sentreep) {
                moveUnderSpecial<AstSenItem::Initial>(nodep);
                break;
            }
            m_namer.getActive(nodep->fileline(), sentreep)->addProcsp(nodep->unlinkFrBack());
            VL_DO_DANGLING(pushDeletep(sentreep->unlinkFrBack()), sentreep);
            break;
        }
        case VAlwaysKwd::ALWAYS: {
            // 'always' without a sensitivity list loops (IEEE 1800-2023 9.2.2.1)
            AstSenTree* const sentreep = nodep->sentreep();
            if (!sentreep) {
                moveUnderSpecial<AstSenItem::Initial>(nodep);
                break;
            }
            // Turn the process into a comb process if equivalent, e.g.: 'always @(a) b = a;'
            if (canBeComb(nodep)) {
                guardFirstEvaluation(nodep, sentreep);
                ++m_statComb;
                moveUnderSpecial<AstSenItem::Combo>(nodep);
            } else {
                m_namer.getActive(nodep->fileline(), sentreep)->addProcsp(nodep->unlinkFrBack());
            }
            VL_DO_DANGLING(pushDeletep(sentreep->unlinkFrBack()), sentreep);
            break;
        }
        case VAlwaysKwd::ASSERT_COVER:  // LCOV_EXCL_START
            nodep->v3fatalSrc("Assertion process should have been lowered by V3Assert");
            break;  // LCOV_EXCL_STOP
        }
    }
    void visit(AstAlwaysPostponed* nodep) override {
        // Might be empty with later optimizations, so this assertion can be removed,
        // but for now it is guaranteed to be not empty.
        UASSERT_OBJ(nodep->stmtsp(), nodep, "Should not be empty");
        // Make a new active for it, needs to be the only item under the active for V3Sched
        AstActive* const activep = m_namer.makeSpecialActive<AstSenItem::Combo>(nodep->fileline());
        activep->addProcsp(nodep->unlinkFrBack());
    }
    void visit(AstAlwaysObserved* nodep) override {
        UASSERT_OBJ(nodep->sentreep(), nodep, "Should have a sentree");
        // Make a new active for it, needs to be the only item under the active for V3Sched
        AstSenTree* const sentreep = nodep->sentreep()->unlinkFrBack();
        m_namer.makeActive(nodep->fileline(), sentreep)->addProcsp(nodep->unlinkFrBack());
    }
    void visit(AstAlwaysReactive* nodep) override {
        UASSERT_OBJ(nodep->sentreep(), nodep, "Should have a sentree");
        // Make a new active for it, needs to be the only item under the active for V3Sched
        AstSenTree* const sentreep = nodep->sentreep()->unlinkFrBack();
        m_namer.makeActive(nodep->fileline(), sentreep)->addProcsp(nodep->unlinkFrBack());
    }

    //--------------------
    void visit(AstCFunc*) override {}  // Accelerate
    void visit(AstVar*) override {}  // Accelerate
    void visit(AstVarScope*) override {}  // Accelerate
    void visit(AstNode* nodep) override { iterateChildren(nodep); }

public:
    // CONSTRUCTORS
    explicit ActiveVisitor(AstNetlist* nodep) {
        std::unordered_set<const AstVarScope*> wholeArrayWrites;
        std::vector<std::pair<AstVarScope*, const AstAlways*>> netDrives;
        std::unordered_set<const AstVarScope*> declaredInitializers;
        std::unordered_set<const AstVarScope*> otherWrites;
        std::unordered_map<const AstVarScope*, std::vector<AstNodeAssign*>> eventWrites;
        // A cell input can be lowered to a temporary driven by a slice of the actual.
        using Forward = std::pair<const AstVarScope*, const AstAlways*>;
        std::unordered_map<const AstVarScope*, std::vector<Forward>> forwarded;
        nodep->foreach([&](AstScope* scopep) {
            for (AstNode* const blockp : scopep->blockspList()) {
                if (const AstAlways* const alwaysp = VN_CAST(blockp, Always)) {
                    const AstAssignW* const assignp = VN_CAST(alwaysp->stmtsp(), AssignW);
                    if (alwaysp->keyword() == VAlwaysKwd::CONT_ASSIGN && assignp
                        && !assignp->nextp() && !assignp->timingControlp()) {
                        const AstVarRef* const fromp = startupSource(assignp->rhsp());
                        const AstVarRef* const top = VN_CAST(assignp->lhsp(), VarRef);
                        // A four-state wire starts at Z before its first drive. Resolved
                        // wires retain their separate drive enables after lowering.
                        if (top && top->varp()->isNet() && !top->varp()->isForced()
                            && !top->varp()->valuep() && !assignp->strengthSpecp()
                            && !top->varp()->dfgTriLowered()
                            && V3Tristate::isDrivenResult(assignp->rhsp())) {
                            netDrives.emplace_back(top->varScopep(), alwaysp);
                        }
                        if (fromp && top && !top->varp()->isForced()
                            && (top->dtypep()->isFourstate()
                                || top->dtypep()->mimicsFourstate())) {
                            forwarded[fromp->varScopep()].emplace_back(top->varScopep(), alwaysp);
                        }
                    }
                }
                if (const AstInitial* const initp = VN_CAST(blockp, Initial)) {
                    // A delay or conditional terminates the guaranteed time-zero prefix.
                    for (const AstNode* stmtp = initp->stmtsp(); stmtp; stmtp = stmtp->nextp()) {
                        const AstAssign* const assignp = VN_CAST(stmtp, Assign);
                        if (!assignp || assignp->timingControlp()) break;
                        const AstConst* const valp = VN_CAST(assignp->rhsp(), Const);
                        const AstVarRef* const refp = VN_CAST(assignp->lhsp(), VarRef);
                        if (!valp || !refp) break;
                        const AstNodeDType* const dtp = refp->dtypep()->skipRefp();
                        if (!valp->num().isFourState() && !refp->varp()->valuep()
                            && dtp->isIntegralOrPacked()
                            && (dtp->mimicsFourstate() || dtp->isFourstate())) {
                            m_initialChanges.insert(refp->varScopep());
                        }
                    }
                }
                const AstAlways* const procp = VN_CAST(blockp, Always);
                const bool blockingProcess
                    = VN_IS(blockp, Initial)
                      || (procp && procp->sentreep()
                          && procp->sentreep()->exists(
                              [](const AstSenItem* p) { return p->isClocked(); }));
                blockp->foreach([&](const AstVarRef* refp) {
                    if (!refp->access().isWriteOrRW()) return;
                    // A variable's default static initialization precedes every process.
                    if (VN_IS(blockp, InitialStatic)) {
                        const AstAssign* const initp = VN_CAST(refp->backp(), Assign);
                        if (initp && initp->lhsp() == refp && VN_IS(initp->rhsp(), CReset)) return;
                        declaredInitializers.insert(refp->varScopep());
                    }
                    AstVarScope* const vscp = refp->varScopep();
                    if (!vscp) return;
                    const AstNodeDType* const dtp = refp->dtypep()->skipRefp();
                    if (!refp->varp()->isIO() && !refp->varp()->isSigPublic()
                        && !refp->varp()->isForced() && !refp->varp()->valuep()
                        && dtp->isIntegralOrPacked()
                        && (dtp->isFourstate() || dtp->mimicsFourstate())) {
                        AstNodeAssign* const ap = VN_CAST(refp->backp(), NodeAssign);
                        const bool eligible = blockingProcess || (procp && VN_IS(ap, AssignDly));
                        if (eligible && ap && (VN_IS(ap, Assign) || VN_IS(ap, AssignDly))
                            && ap->lhsp() == refp
                            && (!ap->timingControlp()
                                || (VN_IS(ap, Assign)
                                    && (VN_IS(ap->rhsp(), Const)
                                        || ap->writeLiteral()
                                               != AstNodeAssign::WriteLiteral::OTHER)))
                            && !refp->varp()->isSigUserRWPublic() && !refp->varp()->isForceable()
                            && !refp->varp()->lifetime().isAutomatic()) {
                            eventWrites[vscp].push_back(ap);
                        } else {
                            otherWrites.insert(vscp);
                        }
                    }
                    if (VN_IS(dtp, UnpackArrayDType)) {
                        const AstArraySel* const selp = VN_CAST(refp->backp(), ArraySel);
                        if (elementRefp(selp) != refp) {
                            wholeArrayWrites.insert(vscp);
                        } else {
                            const AstNode*& ownerp = m_elementWriters[{vscp, selp->bitConst()}];
                            if (!ownerp) ownerp = blockp;
                            if (ownerp != blockp) ownerp = vscp;
                        }
                    }
                    std::vector<AstNode*>& writers = m_writerps[vscp];
                    if (writers.empty() || writers.back() != blockp) writers.push_back(blockp);
                    if (!vscp->user3p()) {
                        vscp->user3p(blockp);
                    } else if (vscp->user3p() != blockp) {
                        vscp->user3p(vscp);
                    }
                });
            }
        });
        // A whole-array or dynamically selected writer may affect every element.
        for (auto it = m_elementWriters.begin(); it != m_elementWriters.end();) {
            if (wholeArrayWrites.count(it->first.first)) {
                it = m_elementWriters.erase(it);
            } else {
                ++it;
            }
        }
        for (const AstVarScope* const vscp : declaredInitializers) m_initialChanges.erase(vscp);
        std::vector<const AstVarScope*> sources;
        std::unordered_set<const AstVarScope*> exactWrites;
        for (const auto& writes : eventWrites) {
            const AstVarScope* const sourcep = writes.first;
            if (declaredInitializers.count(sourcep) || otherWrites.count(sourcep)
                || m_initialChanges.count(sourcep))
                continue;
            const bool multiple = sourcep->user3p() == sourcep;
            bool mixedRegions = false;
            bool everyWriteExact = true;
            bool anyWriteKnown = false;
            for (AstNodeAssign* const assignp : writes.second) {
                AstNodeExpr* const kindp = firstWriteKind(assignp, sourcep);
                const AstConst* const cp = VN_CAST(kindp, Const);
                everyWriteExact
                    &= (cp && cp->num().isEqOne())
                       || assignp->writeLiteral() == AstNodeAssign::WriteLiteral::ALL_X;
                anyWriteKnown |= mayEstablish(kindp);
                mixedRegions |= assignp->type() != writes.second.front()->type();
                kindp->deleteTree();
            }
            // When every store writes binary data or all X, the known-state update
            // follows the data store in the same event region.
            if (!anyWriteKnown || ((multiple || mixedRegions) && !everyWriteExact)) continue;
            if (everyWriteExact) exactWrites.insert(sourcep);
            m_writeSource.emplace(sourcep, sourcep);
            sources.push_back(sourcep);
        }
        while (!sources.empty()) {
            const AstVarScope* const fromp = sources.back();
            sources.pop_back();
            const auto it = forwarded.find(fromp);
            if (it == forwarded.end()) continue;
            for (const auto& edge : it->second) {
                if (edge.first->user3p() == edge.second
                    && m_writeSource.emplace(edge.first, m_writeSource.at(fromp)).second) {
                    sources.push_back(edge.first);
                }
            }
        }
        // A store may be observed through a port after inlining. Update its
        // first-write state in the same event region as the assignment, then
        // compare it with the original value under the original iff condition.
        nodep->foreach([&](AstSenItem* itemp) {
            if (itemp->edgeType() != VEdgeType::ET_CHANGED) return;
            const AstVarRef* const refp = startupSource(itemp->sensp());
            if (!refp) return;
            const auto sourceIt = m_writeSource.find(refp->varScopep());
            if (sourceIt == m_writeSource.end()) return;
            const AstVarScope* const sourcep = sourceIt->second;
            const auto writes = eventWrites.find(sourcep);
            if (writes == eventWrites.end()) return;
            FileLine* const flp = itemp->fileline();
            AstVarScope*& writtenp = m_writtenFlag[sourcep];
            if (!writtenp) {
                writtenp = m_observerFlags.make(flp, sourcep->scopep(), 2);
                // The generated writes below update the whole flag after writer collection.
                m_written[writtenp] = {0, writtenp->dtypep()->grains()};
                const auto constant = [flp](unsigned v) {
                    return new AstConst{flp, AstConst::WidthedValue{}, 2, v};
                };
                sourcep->scopep()->addBlocksp(new AstInitialStatic{
                    flp, new AstAssign{flp, new AstVarRef{flp, writtenp, VAccess::WRITE},
                                       constant(0)}});
                for (AstNodeAssign* const ap : writes->second) {
                    FileLine* const locp = ap->fileline();
                    AstNodeExpr* const kindp = firstWriteKind(ap, sourcep);
                    AstVarRef* const destp = new AstVarRef{locp, writtenp, VAccess::WRITE};
                    AstNodeAssign* const markp = VN_IS(ap, Assign)
                                                     ? new AstAssign{locp, destp, kindp}
                                                     : ap->cloneType(destp, kindp);
                    AstNodeStmt* updatep = markp;
                    if (!exactWrites.count(sourcep)) {
                        updatep = new AstIf{locp,
                                            new AstEq{locp,
                                                      new AstVarRef{locp, writtenp, VAccess::READ},
                                                      constant(0)},
                                            markp};
                    }
                    // A blocking assignment can change the value used by its own predicate.
                    if (VN_IS(ap, Assign) && !VN_IS(kindp, Const) && !ap->timingControlp()) {
                        ap->addHereThisAsNext(updatep);
                    } else {
                        ap->addNextHere(updatep);
                    }
                }
            }
        });
        for (const auto& drive : netDrives) {
            if (drive.first->user3p() == drive.second) m_initialChanges.insert(drive.first);
        }
        std::vector<const AstVarScope*> pending{m_initialChanges.begin(), m_initialChanges.end()};
        while (!pending.empty()) {
            const AstVarScope* const sourcep = pending.back();
            pending.pop_back();
            const auto it = forwarded.find(sourcep);
            if (it == forwarded.end()) continue;
            for (const auto& edge : it->second) {
                if (edge.first->user3p() == edge.second
                    && m_initialChanges.insert(edge.first).second) {
                    pending.push_back(edge.first);
                }
            }
        }
        iterate(nodep);
        // Keep the original value expressions intact while deciding which dataflow
        // is combinational. Only the surviving event lists need this extra input.
        nodep->foreach([&](AstSenItem* itemp) {
            if (itemp->edgeType() != VEdgeType::ET_CHANGED) return;
            const AstVarRef* const refp = startupSource(itemp->sensp());
            if (!refp) return;
            const auto sourceIt = m_writeSource.find(refp->varScopep());
            if (sourceIt == m_writeSource.end() || !eventWrites.count(sourceIt->second)) return;
            const auto flagIt = m_writtenFlag.find(sourceIt->second);
            if (flagIt == m_writtenFlag.end()) return;
            AstVarScope* const writtenp = flagIt->second;
            FileLine* const flp = itemp->fileline();
            auto* const change = new AstEq{flp, new AstVarRef{flp, writtenp, VAccess::READ},
                                           new AstConst{flp, AstConst::WidthedValue{}, 2, 1}};
            AstNodeExpr* valuep = itemp->sensp()->unlinkFrBack();
            const auto& writes = eventWrites.at(sourceIt->second);
            if (std::any_of(writes.begin(), writes.end(), [](const AstNodeAssign* ap) {
                    return ap->writeLiteral() == AstNodeAssign::WriteLiteral::ALL_X;
                })) {
                // A concretized all-X literal can differ from the old backing bits.
                // Keep those bits out of the comparison until an effective write.
                valuep = new AstCond{
                    flp, new AstRedOr{flp, new AstVarRef{flp, writtenp, VAccess::READ}}, valuep,
                    new AstConst{flp, AstConst::WidthedValue{}, valuep->width(), 0}};
            }
            itemp->sensp(new AstConcat{flp, change, valuep});
        });
    }
    ~ActiveVisitor() override {
        V3Stats::addStat("Optimizations, Active, always made combinational", m_statComb);
    }
};

//######################################################################
// Pass 1: collect sample CFuncs and sampling events from covergroup class scopes

class CovergroupCollectVisitor final : public VNVisitor {
    // NODE STATE
    // Netlist:
    //  AstClass::user1p()  -> AstCFunc*.    The sample() CFunc for this covergroup class
    //  AstClass::user2p()  -> AstSenTree*.  Owned sampling event template (if any)

    // STATE
    AstClass* m_classp = nullptr;  // Current covergroup class context, or nullptr

    // VISITORS
    void visit(AstClass* nodep) override {
        if (!nodep->isCovergroup()) return;
        VL_RESTORER(m_classp);
        m_classp = nodep;
        iterateChildren(nodep);
    }

    void visit(AstScope* nodep) override { iterateChildren(nodep); }

    void visit(AstCFunc* nodep) override {
        if (!m_classp) return;
        if (nodep->isCovergroupSample()) m_classp->user1p(nodep);
    }

    void visit(AstCovergroup* nodep) override {
        // V3Covergroup guarantees: only supported-event covergroups survive to V3Active,
        // and they are always inside a covergroup class (so m_classp is set).
        // Unlink eventp from cgp so it survives cgp's deletion,
        // then store it in user2p for use during the second pass.
        m_classp->user2p(nodep->eventp()->unlinkFrBack());
        nodep->unlinkFrBack();
        VL_DO_DANGLING(pushDeletep(nodep), nodep);
    }

    void visit(AstNode* nodep) override { iterateChildren(nodep); }

public:
    // CONSTRUCTORS
    explicit CovergroupCollectVisitor(AstNetlist* nodep) { iterate(nodep); }
    ~CovergroupCollectVisitor() override = default;
};

//######################################################################
// Pass 2: inject automatic sample() calls for covergroup instances

class CovergroupEventBindVisitor final : public VNVisitor {
    AstVarScope* const m_instancep;  // Variable scope for the covergroup instance being sampled
    std::unordered_set<const AstVar*> m_memberps;  // Non-static variables in the covergroup class

    void visit(AstVarRef* nodep) override {
        if (!m_memberps.count(nodep->varp())) return;
        FileLine* const fl = nodep->fileline();
        AstMemberRef* const memberRefp
            = new AstMemberRef{fl, new AstVarRef{fl, m_instancep, VAccess::READ}, nodep->varp()};
        memberRefp->access(nodep->access());
        nodep->replaceWith(memberRefp);
        VL_DO_DANGLING(pushDeletep(nodep), nodep);
    }
    void visit(AstNode* nodep) override { iterateChildren(nodep); }

public:
    CovergroupEventBindVisitor(AstSenTree* eventp, AstClass* classp, AstVarScope* instancep)
        : m_instancep{instancep} {
        classp->foreachMember([&](AstClass* const, AstVar* const varp) {  //
            m_memberps.emplace(varp);
        });
        iterate(eventp);
    }
    ~CovergroupEventBindVisitor() override = default;
};

class CovergroupInjectVisitor final : public VNVisitor {
    // NODE STATE  (set by CovergroupCollectVisitor, consumed here)
    //  AstClass::user1p()  -> AstCFunc*.    The sample() CFunc for this covergroup class
    //  AstClass::user2p()  -> AstSenTree*.  Owned sampling event template (if any)

    // STATE
    ActiveNamer m_namer;  // Reuse active naming infrastructure

    // VISITORS
    void visit(AstScope* nodep) override {
        m_namer.main(nodep);  // Initialize active naming for this scope
        iterateChildren(nodep);
    }

    void visit(AstVarScope* nodep) override {
        // Get the underlying var
        AstVar* const varp = nodep->varp();
        UASSERT_OBJ(varp, nodep, "AstVarScope must have non-null varp");

        // Check if the variable is of covergroup class type
        const AstNodeDType* const dtypep = varp->dtypep();
        UASSERT_OBJ(dtypep, nodep, "AstVar must have non-null dtypep after V3Width");

        const AstClassRefDType* const classRefp = VN_CAST(dtypep, ClassRefDType);
        if (!classRefp) return;

        AstClass* const classp = classRefp->classp();

        // Check if this covergroup has an automatic sampling event
        AstSenTree* const eventp = VN_CAST(classp->user2p(), SenTree);
        if (!eventp) return;  // No automatic sampling for this covergroup

        // V3Covergroup guarantees every supported-event covergroup has a registered sample CFunc
        AstCFunc* const sampleCFuncp = VN_AS(classp->user1p(), CFunc);
        UASSERT_OBJ(sampleCFuncp, nodep,
                    "No sample() CFunc found for covergroup " << classp->name());

        // Create a VarRef to the covergroup instance for the method call
        FileLine* const fl = nodep->fileline();
        AstVarRef* const varrefp = new AstVarRef{fl, nodep, VAccess::READ};

        // Create the CMethodCall to sample()
        // Note: We don't pass arguments in argsp since vlSymsp is passed via argTypes
        AstCMethodCall* const cmethodCallp
            = new AstCMethodCall{fl, varrefp, sampleCFuncp, nullptr};

        cmethodCallp->dtypeSetVoid();
        cmethodCallp->argTypes("vlSymsp");

        // Clone the sensitivity for this active block. References to covergroup members need
        // to select through this particular instance; all other VarRefs retain the VarScopes
        // resolved by V3Scope.
        AstSenTree* senTreep = eventp->cloneTree(false);
        CovergroupEventBindVisitor{senTreep, classp, nodep};

        // Get or create the AstActive node for this sensitivity
        // senTreep is a template used by getActive() which clones it into the AstActive;
        // delete it afterwards as it is not added to the AST directly.
        AstActive* const activep = m_namer.getActive(fl, senTreep);
        VL_DO_DANGLING(pushDeletep(senTreep), senTreep);

        // Wrap the sample() call in an AstAlways so SchedPartition handles it
        // via visit(AstNodeProcedure*) like any other clocked always block.
        activep->addProcsp(
            new AstAlways{fl, VAlwaysKwd::ALWAYS_FF, nullptr, cmethodCallp->makeStmt()});
    }

    void visit(AstClass* nodep) override {
        iterateChildren(nodep);
        // Delete the owned sampling event template stored during collection
        if (AstSenTree* const eventp = VN_CAST(nodep->user2p(), SenTree)) {
            VL_DO_DANGLING(pushDeletep(eventp), eventp);
        }
    }

    void visit(AstActive*) override {}  // Don't iterate into actives
    void visit(AstNode* nodep) override { iterateChildren(nodep); }

public:
    // CONSTRUCTORS
    explicit CovergroupInjectVisitor(AstNetlist* nodep) { iterate(nodep); }
    ~CovergroupInjectVisitor() override = default;
};

//######################################################################
// Active class functions

void V3Active::activeAll(AstNetlist* nodep) {
    UINFO(2, __FUNCTION__ << ":");
    { ActiveVisitor{nodep}; }  // Destruct before checking
    if (v3Global.useCovergroup()) {
        // Add automatic covergroup sampling in two focused passes.
        // user1p/user2p on AstClass span both passes; guards must outlive both visitors.
        const VNUser1InUse user1InUse;
        const VNUser2InUse user2InUse;
        CovergroupCollectVisitor{nodep};  // Pass 1: collect CFuncs and events into user#p
        CovergroupInjectVisitor{nodep};  // Pass 2: inject sample() calls, delete user2p events
    }
    V3Global::dumpCheckGlobalTree("active", 0, dumpTreeEitherLevel() >= 3);
}
