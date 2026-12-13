// -*- mode: C++; c-file-style: "cc-mode" -*-
//*************************************************************************
// DESCRIPTION: Verilator: Deals with tristate logic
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
// V3Tristate's Transformations:
//
// Modify the design to expand tristate logic into its
// corresponding two state representation. At the lowest levels,
//
// In detail:
//
// Over each module, from child to parent:
//   Build a graph, connecting signals together so we can propagate tristates
//     Variable becomes tristate with
//       VAR->isInout
//       VAR->isPullup/isPulldown (converted to AstPullup/AstPulldown
//       BufIf0/1
//   All variables on the LHS need to become tristate when there is:
//       CONST-> with Z value on the RHS of an assignment
//       AstPin with lower connection a tristate
//       A tristate signal on the RHS
//       (this can't generally be determined until that signal is resolved)
//   When LHS becomes tristate, then mark all RHS nodes as tristate
//   so any tristate varrefs on the right will propagate.
//
// Walk graph's tristate indication on each logic block with tristates
// propagating downstream to every other logic block.
//
// Expressions that have Z in them are converted into two state
// drivers and corresponding output enable signals are generated.
// These enable signals get transformed and regenerated through any
// logic that they may go through until they hit the module level.  At
// the module level, all the output enable signals from what can be
// many tristate drivers are combined together to produce a single
// driver and output enable. If the signal propagates up into higher
// modules, then new ports are created for the signal with
// suffixes __en and __out. The original port is turned from an inout
// to an input and the __out port carries the output driver signal and
// the __en port carried the output enable for that driver.
//
// Note 1800-2012 adds user defined resolution functions. This suggests
// long term this code should be scoped-based and resolve all nodes at once
// rather than hierarchically. If/when that is done, make sure to avoid
// duplicating vars and logic that is common between each instance of a
// module.
//
//----------------------------------------------------------------------
//
// Another thing done in this phase is signal strength handling.
//
// Currently they are only supported in assignments and gates parsed as assignments (see verilog.y)
// when any of the cases occurs:
// - it is possible to statically resolve all drivers,
// - all assignments that passed the static resolution have symmetric strengths (the same strength
// is related to both 0 and 1 values).
//
// It is possible to statically resolve all drivers when the strongest assignment has RHS marked as
// non-tristate. If the RHS is equal to z, that assignment has to be skipped. Since the value may
// be not known at Verilation time, cases with tristates on RHS can't be handled statically.
//
// Static resolution is split into 2 parts.
// First part can be done before tristate propagation. It is about removing assignments that are
// weaker or equally strong as the strongest assignment with constant on RHS that has all bits
// the same (equal to 0 or 1). It is done in the following way:
// - The assignment of value 0 (size may be greater than 1), that has greatest strength (the
// one corresponding to 0) of all other assignments of 0, has to be found.
// - The same is done for value '1 and strength corresponding to value 1.
// - The greater of these two strengths is chosen. If they are equal the one that corresponds
// to 1 is taken as the greatest.
// - All assignments, that have strengths weaker or equal to the one that was found before, are
// removed. They are the assignments with constants on the RHS and also all assignments that have
// both strengths non-greater that the one was found, because they are weaker no matter what is on
// RHS.
//
// Second part of static resolution is done after tristate propagation.
// At that moment it is known that some expressions can't be equal to z. The exact value is
// unknown (except the ones with constants that were handled before), so weaker of both strengths
// has to be taken into account. All weaker assignments can be safely removed. It is done in
// similar way to the first part:
// - The assignment with non-tristate RHS with the greatest weaker strength has to be found.
// - Then all not stronger assignments can be removed.
//
// All assignments that are stronger than the strongest with non-tristate RHS are then tried to be
// handled dynamically. Currently it is supported only on assignments with symmetric strengths.
// In this case, the exact value of the RHS doesn't matter. It only matters if it equals z or not.
// Such assignments are handled by changing the values to z of these bits that are overwritten by
// stronger assignments. Then all assignments can be aggregated as they would have equal strengths
// (by | on them and their __en expressions). To change the value to z, the RHS should be & with
// negation of __en expression of stronger assignments. Changing RHS's __en expression is not
// needed, because it will be then aggregated with __en expression of stronger assignments using |,
// so & with the negation can be safely skipped.
// So the values of overwritten bits are actually changed to 0, which doesn't affect stronger
// assignments, because | operation was used.
//
// Dynamic handling is implemented in the following way:
// - group the assignments by their strengths,
// - handle assignments of the same strength by aggregating values with |
// - assign results to var__strength and var__strength__en variables
// - aggregate the results:
// orp = orp | (var__strength & ~enp)
// enp = enp | var__strength__en,
// where orp is aggregated value and enp is aggregated __en value.
//
// There is a possible problem with equally strong assignments, because multiple assignments with
// the same strength, but different values should result in x value, but these values are
// unsupported.
//*************************************************************************

#include "V3PchAstNoMT.h"  // VL_MT_DISABLED_CODE_UNIT

#include "V3Tristate.h"

#include "V3Const.h"
#include "V3Graph.h"
#include "V3Inst.h"
#include "V3Stats.h"
#include "V3Task.h"
#include "V3VNUserAllocator.h"

VL_DEFINE_DEBUG_FUNCTIONS;

//######################################################################

class TristateBaseVisitor VL_NOT_FINAL : public VNVisitor {
public:
    // METHODS
};

//######################################################################
// Graph support classes

class TristateVertex final : public V3GraphVertex {
    VL_RTTI_IMPL(TristateVertex, V3GraphVertex)
    AstNode* const m_nodep;  // Node this vertex represents
    bool m_isTristate = false;  // Logic indicates a tristate
    bool m_feedsTri = false;  // Propagates to a tristate node (on RHS)
    bool m_forwardRead = false;  // Read that forwards a stored Z into a continuous net driver
    bool m_processed = false;  // Tristating was cleaned up
public:
    TristateVertex(V3Graph* graphp, AstNode* nodep)
        : V3GraphVertex{graphp}
        , m_nodep{nodep} {}
    ~TristateVertex() override = default;
    // ACCESSORS
    AstNode* nodep() const VL_MT_STABLE { return m_nodep; }
    const AstVar* varp() const { return VN_CAST(nodep(), Var); }
    string name() const override {
        return ((isTristate() ? "tri\\n"
                 : feedsTri() ? "feed\\n"
                              : "-\\n")
                + (nodep()->prettyTypeNameQ() + " " + cvtToHex(nodep())));
    }
    string dotColor() const override {
        return (varp() ? (isTristate() ? "darkblue"
                          : feedsTri() ? "blue"
                                       : "lightblue")
                       : (isTristate() ? "darkgreen"
                          : feedsTri() ? "green"
                                       : "lightgreen"));
    }
    FileLine* fileline() const override { return nodep()->fileline(); }
    bool isTristate() const VL_MT_SAFE { return m_isTristate; }
    void isTristate(bool flag) { m_isTristate = flag; }
    bool feedsTri() const VL_MT_SAFE { return m_feedsTri; }
    void feedsTri(bool flag) { m_feedsTri = flag; }
    bool forwardRead() const { return m_forwardRead; }
    void forwardRead(bool flag) { m_forwardRead = flag; }
    bool processed() const { return m_processed; }
    void processed(bool flag) { m_processed = flag; }
};

//######################################################################

class TristateGraph final {
    // NODE STATE
    //   AstVar::user4p         -> TristateVertex* for variable being built
    // VNUser4InUse     m_inuser4;   // In visitor below

    // TYPES
public:
    using VarVec = std::vector<AstVar*>;

private:
    // MEMBERS
    V3Graph m_graph;  // Logic graph

public:
    // CONSTRUCTORS
    TristateGraph() { clearAndCheck(); }
    virtual ~TristateGraph() { clearAndCheck(); }
    VL_UNCOPYABLE(TristateGraph);

private:
    // METHODS

    TristateVertex* makeVertex(AstNode* nodep) {
        TristateVertex* vertexp = reinterpret_cast<TristateVertex*>(nodep->user4p());
        if (!vertexp) {
            UINFO(6, "         New vertex " << nodep);
            vertexp = new TristateVertex{&m_graph, nodep};
            nodep->user4p(vertexp);
        }
        return vertexp;
    }

    // METHODS - Graph optimization
    void graphWalkRecurseFwd(TristateVertex* vtxp, int level) {
        // Propagate tristate forward to all sinks
        // For example if on a CONST, propagate through CONCATS to ASSIGN
        // to LHS VARREF of signal to tristate
        if (!vtxp->isTristate()) return;  // tristate involved
        if (vtxp->user() == 1) return;
        vtxp->user(1);  // Recursed
        UINFO(9, "  Mark tri " << level << "  " << vtxp);
        if (!vtxp->varp()) {  // not a var where we stop the recursion
            for (V3GraphEdge& edge : vtxp->outEdges()) {
                TristateVertex* const vvertexp = static_cast<TristateVertex*>(edge.top());
                // Doesn't hurt to not check if already set, but by doing so when we
                // print out the debug messages, we'll see this node at level 0 instead.
                if (!vvertexp->isTristate()) {
                    vvertexp->isTristate(true);
                    graphWalkRecurseFwd(vvertexp, level + 1);
                }
            }
        } else {
            // The assignment's strength can only be evaluated after its source drive is known.
            for (V3GraphEdge& edge : vtxp->outEdges()) {
                TristateVertex* const readp = static_cast<TristateVertex*>(edge.top());
                if (readp->forwardRead() && !readp->isTristate()) {
                    readp->isTristate(true);
                    graphWalkRecurseFwd(readp, level + 1);
                }
            }
            // A variable is tristated.  Find all of the LHS VARREFs that
            // drive this signal; they now need tristate drivers
            for (V3GraphEdge& edge : vtxp->inEdges()) {
                TristateVertex* const vvertexp = static_cast<TristateVertex*>(edge.fromp());
                if (const AstVarRef* const refp = VN_CAST(vvertexp->nodep(), VarRef)) {
                    if (refp->access().isWriteOrRW()
                        // Doesn't hurt to not check if already set, but by doing so when we
                        // print out the debug messages, we'll see this node at level 0 instead.
                        && !vvertexp->isTristate()) {
                        vvertexp->isTristate(true);
                        graphWalkRecurseFwd(vvertexp, level + 1);
                    }
                }
            }
        }
    }
    void graphWalkRecurseBack(TristateVertex* vtxp, int level) {
        // Called only on a tristate node; propagate a feedsTri attribute "backwards"
        // towards any driving nodes, i.e. from a LHS VARREF back to a driving RHS VARREF
        // This way if the RHS VARREF is also tristated we'll connect the
        // enables up to the LHS VARREF. Otherwise if not marked
        // feedsTri() we'll drop the LHS' enables, if any
        if (!(vtxp->isTristate() || vtxp->feedsTri())) return;  // tristate involved
        if (vtxp->user() == 3) return;
        vtxp->user(3);  // Recursed
        UINFO(9, "  Mark feedstri " << level << "  " << vtxp);
        if (!vtxp->varp()) {  // not a var where we stop the recursion
            for (V3GraphEdge& edge : vtxp->inEdges()) {
                TristateVertex* const vvertexp = static_cast<TristateVertex*>(edge.fromp());
                // Doesn't hurt to not check if already set, but by doing so when we
                // print out the debug messages, we'll see this node at level 0 instead.
                if (!vvertexp->feedsTri()) {
                    vvertexp->feedsTri(true);
                    graphWalkRecurseBack(vvertexp, level + 1);
                }
            }
        }
    }

public:
    // METHODS
    bool empty() const { return m_graph.empty(); }
    void clearAndCheck() {
        for (V3GraphVertex& vtx : m_graph.vertices()) {
            const TristateVertex& vvertex = static_cast<TristateVertex&>(vtx);
            if (vvertex.isTristate() && !vvertex.processed()) {
                // Not v3errorSrc as no reason to stop the world
                vvertex.nodep()->v3warn(E_UNSUPPORTED, "Unsupported tristate construct"
                                                       " (in graph; not converted): "
                                                           << vvertex.nodep()->prettyTypeNameQ());
            }
        }
        m_graph.clear();
        AstNode::user4ClearTree();  // Wipe all node user4p's that point to vertexes
    }
    void graphWalk(AstNodeModule* nodep) {
        UINFO(9, " Walking " << nodep);
        for (V3GraphVertex& vtx : m_graph.vertices()) {
            graphWalkRecurseFwd(static_cast<TristateVertex*>(&vtx), 0);
        }
        for (V3GraphVertex& vtx : m_graph.vertices()) {
            graphWalkRecurseBack(static_cast<TristateVertex*>(&vtx), 0);
        }
        if (dumpGraphLevel() >= 9) m_graph.dumpDotFilePrefixed("tri_pos__" + nodep->name());
    }
    void associate(AstNode* fromp, AstNode* top) {
        new V3GraphEdge{&m_graph, makeVertex(fromp), makeVertex(top), 1};
    }
    void deleteVerticesFromSubtreeRecurse(AstNode* nodep) {
        if (!nodep) return;
        // Skip vars, because they may be connected to more than one varref
        if (!VN_IS(nodep, Var)) {
            TristateVertex* const vertexp = reinterpret_cast<TristateVertex*>(nodep->user4p());
            if (vertexp) vertexp->unlinkDelete(&m_graph);
        }
        if (AstNode* const refp = nodep->op1p()) deleteVerticesFromSubtreeRecurse(refp);
        if (AstNode* const refp = nodep->op2p()) deleteVerticesFromSubtreeRecurse(refp);
        if (AstNode* const refp = nodep->op3p()) deleteVerticesFromSubtreeRecurse(refp);
        if (AstNode* const refp = nodep->op4p()) deleteVerticesFromSubtreeRecurse(refp);
    }
    bool forwardsDrive(const AstNodeVarRef* refp) const {
        const auto* const vertexp = reinterpret_cast<TristateVertex*>(refp->user4p());
        return vertexp && vertexp->forwardRead();
    }
    void forwardRead(AstVarRef* refp) { makeVertex(refp)->forwardRead(true); }
    void setTristate(AstNode* nodep) { makeVertex(nodep)->isTristate(true); }
    bool isTristate(const AstNode* nodep) {
        const TristateVertex* const vertexp = reinterpret_cast<TristateVertex*>(nodep->user4p());
        return vertexp && vertexp->isTristate();
    }
    bool feedsTri(const AstNode* nodep) {
        const TristateVertex* const vertexp = reinterpret_cast<TristateVertex*>(nodep->user4p());
        return vertexp && vertexp->feedsTri();
    }
    void didProcess(AstNode* nodep, bool quiet = false) {
        if (TristateVertex* const vertexp = reinterpret_cast<TristateVertex*>(nodep->user4p())) {
            // We don't warn if no vertexp->isTristate() as the creation
            // process makes midling nodes that don't have it set
            vertexp->processed(true);
        } else if (!quiet) {
            // Not v3errorSrc as no reason to stop the world
            nodep->v3warn(E_UNSUPPORTED,
                          "Unsupported tristate construct (not in propagation graph): "
                              << nodep->prettyTypeNameQ());
        }
    }
    // ITERATOR METHODS
    VarVec tristateVars() {
        // Return all tristate variables
        VarVec v;
        for (const V3GraphVertex& vtx : m_graph.vertices()) {
            const TristateVertex& vvertex = static_cast<const TristateVertex&>(vtx);
            if (vvertex.isTristate()) {
                if (AstVar* const nodep = VN_CAST(vvertex.nodep(), Var)) v.push_back(nodep);
            }
        }
        return v;
    }
};

//######################################################################
// Read a packed output stream back in the child's bit order after changing it to an input.
class TristateStreamReadVisitor final : public VNVisitor {
    // STATE
    AstNodeModule* const m_modp;  // Module receiving readback temporaries
    int& m_unique;  // Temporary numbering within this readback pass
    const bool m_sense;  // Resolved enable expression built after visiting the modules

    // VISITORS
    void visit(AstNodeStream* nodep) override {
        iterateChildren(nodep);
        if (!nodep->lhsp()->dtypep()->skipRefp()->isIntegralOrPacked()) return;
        AstNodeExpr* const fromp = V3Const::constifyEdit(nodep->lhsp()->unlinkFrBack());
        if (VN_IS(nodep, StreamL)) {
            const int slice
                = std::min<uint32_t>(VN_AS(nodep->rhsp(), Const)->toUInt(), fromp->width());
            const int remainder = fromp->width() % slice;
            nodep->lhsp(fromp);
            if (remainder) {
                // Unpacking leaves the short slice at the LSB. Read it first when
                // reconstructing the child's stream (IEEE 1800-2023 11.4.14.3).
                // Evaluate the operand once so nested streams do not duplicate readback trees.
                AstVar* const readp = new AstVar{
                    nodep->fileline(), VVarType::MODULETEMP,
                    (m_sense ? "__VtriStreamSense" : "__VtriStreamRead") + cvtToStr(m_unique++),
                    fromp->dtypep()};
                m_modp->addStmtsp(readp);
                m_modp->addStmtsp(new AstAlways{new AstAssignW{
                    nodep->fileline(), new AstVarRef{nodep->fileline(), readp, VAccess::WRITE},
                    fromp->unlinkFrBack()}});
                AstNodeExpr* const shortp = new AstSel{
                    nodep->fileline(), new AstVarRef{nodep->fileline(), readp, VAccess::READ}, 0,
                    remainder};
                AstNodeExpr* const fullp = new AstSel{
                    nodep->fileline(), new AstVarRef{nodep->fileline(), readp, VAccess::READ},
                    remainder, readp->width() - remainder};
                nodep->lhsp(fullp);
                nodep->dtypeFrom(fullp);
                VNRelinker relinker;
                nodep->unlinkFrBack(&relinker);
                relinker.relink(new AstConcat{nodep->fileline(), shortp, nodep});
            }
        } else {
            nodep->replaceWith(fromp);
            VL_DO_DANGLING(pushDeletep(nodep), nodep);
        }
    }
    void visit(AstNode* nodep) override { iterateChildren(nodep); }

    // CONSTRUCTORS
    TristateStreamReadVisitor(AstNodeModule* const modp, int& unique, bool sense)
        : m_modp{modp}
        , m_unique{unique}
        , m_sense{sense} {}

public:
    // METHODS
    static void apply(AstNodeExpr* const nodep, AstNodeModule* const modp, int& unique,
                      bool sense = false) {
        TristateStreamReadVisitor visitor{modp, unique, sense};
        visitor.iterateAndNextNull(nodep);
    }
};

// Given a node, flip variable references from LValue to RValue (i.e. make it an input).
// See also V3LinkLValue::linkLValueSet.
class TristatePinVisitor final : public TristateBaseVisitor {
    TristateGraph& m_tgraph;  // Tristate graph being updated
    const bool m_lvalue;  // Flip to be an LVALUE
    // VISITORS
    // AstNodeVarRef, not just AstVarRef: a cross-hierarchy pin expression into an
    // interface (.pin(iface.net)) is an AstVarXRef and needs the same access flip.
    void visit(AstNodeVarRef* nodep) override {
        UASSERT_OBJ(!nodep->access().isRW(), nodep, "Tristate unexpected on R/W access flip");
        if (m_lvalue && !nodep->access().isWriteOrRW()) {
            UINFO(9, "  Flip-to-LValue " << nodep);
            nodep->access(VAccess::WRITE);
        } else if (!m_lvalue && !nodep->access().isReadOnly()) {
            UINFO(9, "  Flip-to-RValue " << nodep);
            nodep->access(VAccess::READ);
            // Mark the ex-output as tristated
            UINFO(9, "  setTristate-subpin " << nodep->varp());
            m_tgraph.setTristate(nodep->varp());
        }
    }
    void visit(AstArraySel* nodep) override {
        // Doesn't work because we'd set lvalue on the array index's var
        UASSERT_OBJ(!m_lvalue, nodep, "ArraySel conversion to output, under tristate node");
        iterateChildren(nodep);
    }
    void visit(AstSliceSel* nodep) override {
        // Doesn't work because we'd set lvalue on the array index's var
        UASSERT_OBJ(!m_lvalue, nodep, "SliceSel conversion to output, under tristate node");
        iterateChildren(nodep);
    }
    void visit(AstNode* nodep) override { iterateChildren(nodep); }

public:
    // CONSTRUCTORS
    TristatePinVisitor(AstNode* nodep, TristateGraph& tgraph, bool lvalue)
        : m_tgraph(tgraph)  // Need () or GCC 4.8 false warning
        , m_lvalue{lvalue} {
        iterate(nodep);
    }
    ~TristatePinVisitor() override = default;
};

//######################################################################

class TristateVisitor final : public TristateBaseVisitor {
    // NODE STATE
    //   *::user1p              -> pointer to output enable __en expressions
    //   *::user2               -> int - visit and diagnostic flags, see U2_ enum
    //   AstVar::user3p         -> See AuxAstVar via m_varAux
    // See TristateGraph:
    //   AstVar::user4p         -> TristateVertex* for variable being built
    //   AstStmt::user4p        -> TristateVertex* for this statement
    const VNUser1InUse m_inuser1;
    const VNUser2InUse m_inuser2;
    const VNUser3InUse m_inuser3;
    const VNUser4InUse m_inuser4;

    struct AuxAstVar final {
        AstPull* pullp = nullptr;  // pullup/pulldown direction (whole variable)
        AstVar* outVarp = nullptr;  // output __out var
        bool hierDriver = false;  // Private resolved value/enable sent to a descendant net
        AstVar* inputDriveEnp = nullptr;  // Enable of the input net's contribution to its parent
        bool fullyWritten = false;  // Every bit has a driver
        bool nonProceduralWrite = false;  // This member also has a nonprocedural writer
        bool hasVirtualWriter = false;  // A virtual interface can update the stored value
        bool virtualWrite = false;  // Stored drive enable updated through a virtual interface
        bool ifaceTristate = false;  // Interface var known to be tristate (set when the
                                     // interface module is processed). Lets a module that
                                     // drives this var across hierarchy with a plain (non-Z)
                                     // assign be recognised as a tristate contributor even
                                     // though that module's own graph has no Z on the net.
        std::map<int, int> bitPulls;  // Per-bit pull: bit_index -> direction (1=up, 0=down)
    };

    struct StrengthPort final {
        AstVar* const datap;
        AstVar* const enablep;
        const VStrength strength;
    };
    std::map<AstVar*, std::vector<StrengthPort>> m_strengthPorts;
    VNUser3Allocator<AstVar, AuxAstVar> m_varAux;

    struct HierTransfer final {
        AstNodeModule* modulep;
        AstAlways* stmtp;
        AstVar* sensedVarp;  // A mask transfer is needed only if this variable's Z state is read
    };

    struct HierRead final {
        bool written = false;
        AstVar* disabledp = nullptr;  // Released bits of a hierarchically assigned variable
        AstVar* driveEnp = nullptr;  // Enable produced when resolving a tristate source
        AstVar* senseEnp = nullptr;  // Driven bits observed by a hierarchical reader
    };
    std::map<AstVar*, HierRead> m_hierReads;
    std::unordered_set<AstVar*> m_observedDrive;  // Nets whose floating bits reach an observer
    std::unordered_map<AstVar*, AstVar*> m_snapshotMasks;  // Per-invocation saved drive masks
    std::unordered_map<AstVar*, AstVar*> m_aliasMasks;  // Shared mask for observed net aliases
    struct ParentSense final {
        AstNodeExpr* actualp;  // Packed parent actual in the child's bit order
        std::vector<AstVarRef*> refs;  // Value operands, excluding select indices and slice sizes
    };
    std::map<AstVar*, std::map<AstCell*, ParentSense>> m_senseParents;

    // TYPES
    struct RefStrength final {
        AstNodeVarRef* m_varrefp;  // Variable reference this strength/enable info was found on
        AstNodeAssign* m_assignp;  // Assignment containing m_varrefp
        const AstNode* m_procedurep;  // Procedural block or subroutine containing m_assignp
        AstNodeExpr* m_enLhsp;  // Procedural enable LHS with same footprint as m_varrefp
        AstNodeVarRef* m_enVarrefp;  // Variable reference within m_enLhsp to retarget
        AstNodeExpr* m_enRhsp;  // Procedural enable value matching m_enLhsp
        VStrength m_strength;  // Drive strength of the assignment/procedural write
        AstDelay* m_delayp;  // Explicit delay on the continuous assignment
        RefStrength(AstNodeVarRef* varrefp, AstNodeAssign* assignp, const AstNode* procedurep,
                    AstNodeExpr* enLhsp, AstNodeVarRef* enVarrefp, AstNodeExpr* enRhsp,
                    VStrength strength, AstDelay* delayp)
            : m_varrefp{varrefp}
            , m_assignp{assignp}
            , m_procedurep{procedurep}
            , m_enLhsp{enLhsp}
            , m_enVarrefp{enVarrefp}
            , m_enRhsp{enRhsp}
            , m_strength{strength}
            , m_delayp{delayp} {}
    };
    struct LhsProjection final {
        AstNodeExpr* m_lhsp;  // LHS giving the enable assign
        AstNodeVarRef* m_varrefp;  // Variable reference within m_lhsp to retarget to enable var
        AstNodeExpr* m_enp;  // Procedural enable value to assign through m_lhsp
    };
    struct ProcAssignStorage final {
        AstVar* m_datap;  // Value retained after deassign
        AstVar* m_enp;  // Driven bits retained after deassign
    };
    struct ProceduralEnable final {
        AstNodeExpr* m_lhsp;  // Enable LHS piece to concat onto the combined assignment LHS
        AstNodeExpr* m_rhsp;  // Enable value piece to concat onto the combined assignment RHS
    };
    using RefStrengthVec = std::vector<RefStrength>;
    using VarMap = std::map<AstVar*, RefStrengthVec*>;
    using Assigns = std::vector<AstAssignW*>;
    using VarToAssignsMap = std::map<AstVar*, Assigns>;
    using AssignEnableMap = std::map<AstNodeAssign*, AstNodeExpr*>;
    using ProceduralEnableMap = std::map<AstNodeAssign*, std::vector<ProceduralEnable>>;
    enum : uint8_t {
        U2_GRAPHING = 1,  // bit[0] if did m_graphing visit
        U2_NONGRAPH = 2,  // bit[1] if did !m_graphing visit
        U2_BOTH = 3,  // Both visit bits set
        U2_PULL_UNSUPPORTED = 4,  // Pull propagation already diagnosed this node
        U2_ARRAY_WIRING = 8  // Net with a driver, or reference on a known array wiring path
    };

    // MEMBERS
    bool m_graphing = false;  // Major mode - creating graph
    //
    AstNodeModule* m_modp = nullptr;  // Current module
    AstCell* m_cellp = nullptr;  // current cell
    VarMap m_lhsmap;  // Tristate left-hand-side driver map
    std::vector<std::pair<AstIf*, AstNodeFTask*>>
        m_booleanConditions;  // Conditions in the current module
    std::unordered_set<const AstNodeExpr*>
        m_senseOperands;  // Operands forwarded to a sensed input
    std::vector<AstAssignW*> m_senseAssignments;  // Resolve masks after gathering every driver
    std::set<const AstVar*> m_openInputNets;  // Inputs that can be floating in some instance
    std::unordered_set<const AstVarRef*> m_unusedInputReads;  // Wiring with no consumer
    std::unordered_map<const AstVar*, std::vector<std::pair<int, int>>> m_drivenSlices;
    std::unordered_set<AstVar*> m_outputStorageVars;  // Output variables retaining local storage
    std::unordered_set<const AstVar*> m_provenDriven;  // Sources proven non-Z in every instance
    VarToAssignsMap m_assigns;  // Assigns in current module
    AssignEnableMap m_assignEnps;  // Raw enable expression for each procedural assignment
    ProceduralEnableMap m_proceduralEnables;  // Enable updates to merge into assignments
    std::map<AstVar*, ProcAssignStorage> m_procAssignVars;  // Storage to retain at deassign
    int m_unique = 0;
    bool m_alhs = false;  // On LHS of assignment
    bool m_inAlias = false;  // Inside alias statement
    bool m_processedIfaces = false;  // Interface modules already processed (interfaces-first pass)
    VStrength m_currentStrength = VStrength::STRONG;  // Current strength of assignment,
                                                      // Used only on LHS of assignment
    AstDelay* m_currentDelayp = nullptr;  // Delay of assignment currently collecting LHS drivers
    const AstNode* m_logicp = nullptr;  // Current logic being built
    AstNodeAssign* m_assignp = nullptr;  // Current assignment
    const AstNode* m_procedurep = nullptr;  // Current procedural block or subroutine
    TristateGraph m_tgraph;  // Logic graph
    // Map: interface AstVar* -> list of per-module (enVarp, outVarp) contribution pairs
    std::map<AstVar*, std::vector<std::pair<AstVar*, AstVar*>>> m_ifaceContribs;

    AstNode* m_hierForceTargetp = nullptr;  // Hierarchical force/release target handled by V3Force
    std::map<AstVar*, AstVar*> m_forceEnVars;  // Resolved enables of collapsed, forced nets

    std::map<AstVar*, AstVar*> m_forceDataVars;  // Shared targets behind public ports

    // STATS
    VDouble0 m_statTriSigs;  // stat tracking

    // METHODS
    string dbgState() const {
        string o = (m_graphing ? " gr " : " ng ");
        if (m_alhs) o += "alhs ";
        return o;
    }
    void modAddStmtp(AstNode* nodep, AstNode* newp) {
        if (!m_modp) {
            nodep->v3warn(E_UNSUPPORTED,
                          "Unsupported: Creating tristate signal not underneath a module: "
                              << nodep->prettyNameQ());
        } else {
            m_modp->addStmtsp(newp);
        }
    }
    void associateLogic(AstNode* fromp, AstNode* top) {
        if (m_logicp) m_tgraph.associate(fromp, top);
    }
    AstConst* newAllZerosOrOnes(AstNode* nodep, bool ones) {
        V3Number num{nodep, nodep->width()};
        if (ones) num.setAllBits1();
        AstConst* const newp = new AstConst{nodep->fileline(), num};
        return newp;
    }
    // Create AstVarXRef with inlinedDots copied from a source xref
    AstVarXRef* newVarXRef(FileLine* fl, AstVar* varp, const string& dotted, VAccess access,
                           const string& inlinedDots) {
        AstVarXRef* const xrefp = new AstVarXRef{fl, varp, dotted, access};
        xrefp->inlinedDots(inlinedDots);
        return xrefp;
    }
    // Check if a module accesses an interface through a modport, by looking up
    // the first component of the dotted path among the module's interface port vars.
    // No symbol table is available at V3Tristate time, so linear scan is required.
    AstModport* findModportForDotted(AstNodeModule* modp, const string& dottedPath) {
        if (dottedPath.empty()) return nullptr;
        const string firstComp = dottedPath.substr(0, dottedPath.find('.'));
        for (AstNode* const stmtp : modp->stmtspList()) {
            AstVar* const ivarp = VN_CAST(stmtp, Var);
            if (!ivarp || ivarp->name() != firstComp) continue;
            const AstIfaceRefDType* const ifaceDtp
                = VN_CAST(ivarp->dtypep()->skipRefp(), IfaceRefDType);
            if (ifaceDtp && ifaceDtp->modportp()) return ifaceDtp->modportp();
            break;
        }
        return nullptr;
    }
    static bool readsResolvedPort(const AstVar* varp) {
        return varp->declDirection().isInout() || varp->isPlainOutputNet();
    }
    bool useParentSense(AstVar* varp) const {
        return readsResolvedPort(varp) && !m_modp->isTop() && !m_forceEnVars.count(varp);
    }
    AstNodeExpr* getEnp(AstNode* nodep) {
        if (nodep->user1p()) {
            if (AstNodeVarRef* const refp = VN_CAST(nodep, NodeVarRef)) {
                if (refp->varp()->isIO() && !m_forceEnVars.count(refp->varp())
                    && !m_senseOperands.count(refp) && !m_tgraph.forwardsDrive(refp)
                    && !m_openInputNets.count(refp->varp())
                    && !(refp->access().isReadOnly() && useParentSense(refp->varp()))) {
                    // When reading a tri-state port, we can always use the value
                    // because such port will have resolution logic in upper module.
                    AstNode* const unusedp = nodep->user1p();
                    if (!unusedp->backp()) pushDeletep(unusedp);
                    nodep->user1p(newAllZerosOrOnes(nodep, true));
                }
            }
        } else {
            // There's no select being built yet, so add what will become a
            // constant output enable driver of all 1's
            nodep->user1p(newAllZerosOrOnes(nodep, true));
        }
        // Otherwise return the previous output enable
        return VN_AS(nodep->user1p(), NodeExpr);
    }
    // Add a ModportVarRef for varp to modportp if not already present
    void addModportVarRefIfMissing(AstModport* modportp, AstVar* varp, VDirection dir) {
        for (AstNode* const mrp : modportp->varspList()) {
            AstModportVarRef* const mvrp = VN_CAST(mrp, ModportVarRef);
            if (mvrp && mvrp->varp() == varp) return;  // Already present
        }
        AstModportVarRef* const mvrp = new AstModportVarRef{varp->fileline(), varp->name(), dir};
        mvrp->varp(varp);
        modportp->addVarsp(mvrp);
    }
    AstVar* getCreateEnVarp(AstVar* invarp, bool isTop) {
        // Return the master __en for the specified input variable
        if (!invarp->user1p()) {
            AstVar* const newp
                = new AstVar{invarp->fileline(), isTop ? VVarType::VAR : VVarType::MODULETEMP,
                             invarp->name() + "__en", invarp};
            // Inherited VDirection::INPUT
            UINFO(9, "       newenv " << newp);
            // If the variable belongs to a different module (e.g. interface),
            // create __en in that module so VarXRefs with the same dotted path can reach it.
            AstNodeModule* const ownerModp = findParentModule(invarp);
            if (ownerModp && ownerModp != m_modp) {
                ownerModp->addStmtsp(newp);
                // Add __en to any modports that reference the original var,
                // so VarXRefs through modport paths can resolve it.
                for (AstNode* const stmtp : ownerModp->stmtspList()) {
                    AstModport* const modportp = VN_CAST(stmtp, Modport);
                    if (!modportp) continue;
                    for (AstNode* const mrp : modportp->varspList()) {
                        AstModportVarRef* const mvrp = VN_CAST(mrp, ModportVarRef);
                        if (mvrp && mvrp->varp() == invarp) {
                            addModportVarRefIfMissing(modportp, newp, VDirection::INPUT);
                            break;
                        }
                    }
                }
            } else {
                modAddStmtp(invarp, newp);
            }
            invarp->user1p(newp);  // find envar given invarp
        }
        return VN_AS(invarp->user1p(), Var);
    }
    AstVar* readEnablep(AstVar* varp) {
        const auto it = m_forceEnVars.find(varp);
        return it == m_forceEnVars.end() ? getCreateEnVarp(varp, false) : it->second;
    }
    bool hasHierVariableDriver(AstVar* varp) const {
        const auto it = m_hierReads.find(varp);
        return it != m_hierReads.end() && it->second.disabledp;
    }
    AstVar* localReadEnablep(AstVar* varp) {
        // The child exports its own drive enable, but every read sees all drivers on the port.
        if (useParentSense(varp)) {
            m_hierReads.emplace(varp, HierRead{});
            return hierSenseEnablep(varp);
        }
        return hasHierVariableDriver(varp) ? hierSenseEnablep(varp) : readEnablep(varp);
    }
    AstVarRef* newEnVarRefp(const AstVarRef* origp) {
        // Read of the __en variable of origp, which lives beside the original, e.g. in a package
        AstVarRef* const refp
            = new AstVarRef{origp->fileline(), localReadEnablep(origp->varp()), VAccess::READ};
        refp->classOrPackagep(origp->classOrPackagep());
        return refp;
    }
    AstConst* getNonZConstp(AstConst* const constp) {
        FileLine* const fl = constp->fileline();
        V3Number numz{constp, constp->width()};
        numz.opBitsZ(constp->num());  // Z->1, else 0
        V3Number numz0{constp, constp->width()};
        numz0.opNot(numz);  // Z->0, else 1
        return new AstConst{fl, numz0};
    }
    static bool collectSenseRefs(AstNodeExpr* exprp, std::vector<AstVarRef*>& refs) {
        if (AstVarRef* const refp = VN_CAST(exprp, VarRef)) {
            refs.push_back(refp);
            return true;
        }
        if (AstSel* const selp = VN_CAST(exprp, Sel)) return collectSenseRefs(selp->fromp(), refs);
        if (AstNodeStream* const streamp = VN_CAST(exprp, NodeStream)) {
            return collectSenseRefs(streamp->lhsp(), refs);
        }
        if (AstConcat* const concatp = VN_CAST(exprp, Concat)) {
            return collectSenseRefs(concatp->lhsp(), refs)
                   && collectSenseRefs(concatp->rhsp(), refs);
        }
        return false;
    }
    // A narrow actual senses the low bits. The unconnected high bits retain
    // the child's own value or enable. A wide actual contributes only its low bits.
    static AstNodeExpr* outputReadback(AstNodeExpr* actualp, AstVar* childp) {
        FileLine* const fl = actualp->fileline();
        const int difference = childp->width() - actualp->width();
        if (difference < 0) return new AstSel{fl, actualp, 0, childp->width()};
        if (!difference) return actualp;
        AstNodeExpr* const highp = new AstSel{fl, new AstVarRef{fl, childp, VAccess::READ},
                                              actualp->width(), difference};
        return new AstConcat{fl, highp, actualp};
    }
    void connectParentSense(AstVar* portp, AstCell* cellp, AstNodeExpr* actualp,
                            AstVar* enablep = nullptr) {
        if (m_senseParents.count(portp) && m_senseParents.at(portp).count(cellp)) return;
        // Keep the connection shape until the upper module's enable is resolved.
        AstNodeExpr* const copyp = actualp->cloneTreePure(false);
        std::vector<AstVarRef*> refs;
        if (!collectSenseRefs(copyp, refs)) {
            pushDeletep(copyp);
            return;
        }
        const bool observed = m_hierReads[portp].senseEnp;
        for (AstVarRef* const refp : refs) {
            m_hierReads.emplace(refp->varp(), HierRead{});
            if (observed) hierSenseEnablep(refp->varp());
        }
        m_senseParents[portp].emplace(
            cellp, ParentSense{enablep ? outputReadback(copyp, enablep) : copyp, std::move(refs)});
    }
    AstVar* hierSenseEnablep(AstVar* varp) {
        AstVar*& sensep = m_hierReads.at(varp).senseEnp;
        if (!sensep) {
            sensep = new AstVar{varp->fileline(), VVarType::MODULETEMP,
                                varp->name() + "__VhierReadEn", varp->dtypep()};
            findParentModule(varp)->addStmtsp(sensep);
            const auto it = m_senseParents.find(varp);
            if (it != m_senseParents.end()) {
                for (const auto& parent : it->second) {
                    for (const AstVarRef* const refp : parent.second.refs) {
                        hierSenseEnablep(refp->varp());
                    }
                }
            }
        }
        return sensep;
    }
    AstVarXRef* hierReadEnablep(AstVarXRef* refp) {
        AstVar* const varp = refp->varp();
        const auto mask = m_aliasMasks.find(varp);
        if (mask != m_aliasMasks.end()) {
            return newVarXRef(refp->fileline(), mask->second, refp->dotted(), VAccess::READ,
                              refp->inlinedDots());
        }
        // Reader and owner may be visited in either order. Connect the resolved enable
        // after all modules have been processed.
        AstVar* const enp = m_hierReads.count(varp) ? hierSenseEnablep(varp) : readEnablep(varp);
        return newVarXRef(refp->fileline(), enp, refp->dotted(), VAccess::READ,
                          refp->inlinedDots());
    }

    AstNodeExpr* readEnableWithPulls(AstVar* varp, AstNodeVarRef* enablep) {
        // A collapsed force supplies its own resolved mask and can override even a pull.
        if (m_forceEnVars.count(varp) || (!m_varAux(varp).pullp && !hasPerBitPulls(varp))) {
            return enablep;
        }
        return new AstOr{enablep->fileline(), enablep, newPullMask(varp)};
    }
    // A child output can reach a packed element through an unpacked array.
    // Resolve the drivers of that element together, then write the result into
    // the original array so indexed, hierarchical, and public reads share storage.
    // An array of enable masks is needed only for reads that observe Z.
    using ArrayIndex = std::vector<int>;
    struct ResolvedArray final {
        std::map<ArrayIndex, AstVar*> elements;
        std::set<ArrayIndex> variableElements;
        AstVar* maskp = nullptr;
    };
    std::unordered_map<AstVar*, ResolvedArray> m_resolvedArrays;
    std::map<AstVar*, AstVar*> m_storedArrayMasks;  // Sampled enables for procedural output arrays
    std::unordered_set<const AstVar*>
        m_valueOnlyOutputs;  // Unpacked outputs with no drive observer
    std::vector<AstVar*> m_arrayOrder;  // AST traversal order for generated assignments
    std::map<AstVar*, AstVar*> m_arrayElementEnables;

    struct ArrayForceSite final {
        AstNode* tailp;  // Last statement of the lowered data and mask force or release
        const AstVarXRef* pathp;
    };
    std::unordered_map<AstVar*, std::vector<ArrayForceSite>> m_arrayForceSites;

    void addResolvedArray(AstVar* varp) {
        if (m_resolvedArrays.emplace(varp, ResolvedArray{}).second) m_arrayOrder.push_back(varp);
    }

    static AstNodeVarRef* arrayBasep(AstNodeExpr* nodep) {
        while (AstArraySel* const selp = VN_CAST(nodep, ArraySel)) nodep = selp->fromp();
        return VN_CAST(nodep, NodeVarRef);
    }

    static ArrayIndex constantArrayIndex(AstNodeVarRef* refp) {
        ArrayIndex indices;
        AstNodeExpr* basep = refp;
        while (AstArraySel* const selp = VN_CAST(basep->backp(), ArraySel)) {
            if (selp->fromp() != basep) break;
            const auto* const arrayp = VN_CAST(basep->dtypep()->skipRefp(), UnpackArrayDType);
            if (!arrayp) return {};
            AstNodeExpr* foldedp = nullptr;
            const AstConst* valuep = VN_CAST(selp->bitp(), Const);
            if (!valuep && refp->access().isWriteOrRW() && selp->bitp()->isPure()) {
                // A declared lower bound may leave constant arithmetic in the normalized index.
                foldedp = V3Const::constifyEdit(selp->bitp()->cloneTree(false));
                valuep = VN_CAST(foldedp, Const);
            }
            const bool valid
                = valuep && !valuep->num().isFourState() && valuep->num().fitsInUInt()
                  && valuep->toUInt() < static_cast<unsigned>(arrayp->elementsConst());
            if (valid) indices.push_back(valuep->toUInt());
            if (foldedp) VL_DO_DANGLING(foldedp->deleteTree(), foldedp);
            if (!valid) return {};
            basep = selp;
        }
        if (!basep->dtypep()->skipRefp()->isIntegralOrPacked()) indices.clear();
        return indices;
    }

    static AstNodeExpr* selectArrayElement(AstNodeExpr* fromp, const ArrayIndex& indices) {
        FileLine* const fl = fromp->fileline();
        for (const int index : indices) fromp = new AstArraySel{fl, fromp, index};
        return fromp;
    }

    // Unpacked dimensions pair in declared order, including opposite index directions.
    static ArrayIndex reversedDimensions(const AstNodeDType* lhsDtp, const AstNodeDType* rhsDtp,
                                         bool sameElementType) {
        ArrayIndex sizes;
        lhsDtp = lhsDtp->skipRefp();
        rhsDtp = rhsDtp->skipRefp();
        while (const auto* const lhsp = VN_CAST(lhsDtp, UnpackArrayDType)) {
            const auto* const rhsp = VN_CAST(rhsDtp, UnpackArrayDType);
            if (!rhsp || lhsp->elementsConst() != rhsp->elementsConst()) return {};
            const bool reverse = lhsp->rangep()->ascending() != rhsp->rangep()->ascending();
            sizes.push_back(reverse ? lhsp->elementsConst() : 0);
            lhsDtp = lhsp->subDTypep()->skipRefp();
            rhsDtp = rhsp->subDTypep()->skipRefp();
        }
        if (!lhsDtp->isIntegralOrPacked() || !rhsDtp->isIntegralOrPacked()
            || (sameElementType && !lhsDtp->similarDType(rhsDtp)))
            return {};
        return sizes;
    }
    static ArrayIndex correspondingIndex(ArrayIndex index, const ArrayIndex& reversedSizes) {
        for (size_t dim = 0; dim < index.size(); ++dim) {
            if (reversedSizes[dim]) index[dim] = reversedSizes[dim] - 1 - index[dim];
        }
        return index;
    }

    // Forward whole-array net drivers in declaration order. Only indices referenced
    // in the connected arrays need scalar wiring; every other element floats.
    void expandArrayCopies(AstNetlist* rootp) {
        struct Copy final {
            AstAssignW* assignp;
            AstVarRef* dstp;
            AstVarRef* srcp;
            ArrayIndex reversedSizes;
        };
        std::vector<Copy> copies;
        std::map<AstVar*, std::vector<size_t>> adjacent;
        std::set<AstNodeVarRef*> wholeWrites;
        rootp->foreach([&](AstAssignW* assignp) {
            AstVarRef* const dstp = VN_CAST(assignp->lhsp(), VarRef);
            AstNodeExpr* rhsp = assignp->rhsp();
            if (AstCvtUnpackToUnpack* const cvtp = VN_CAST(rhsp, CvtUnpackToUnpack)) {
                rhsp = cvtp->fromp();
            }
            AstVarRef* const srcp = VN_CAST(rhsp, VarRef);
            if (!dstp || !srcp || !dstp->varp()->isNet() || !srcp->varp()->isNet()) return;
            ArrayIndex reversedSizes = reversedDimensions(dstp->dtypep(), srcp->dtypep(), false);
            if (reversedSizes.empty()) return;
            adjacent[dstp->varp()].push_back(copies.size());
            adjacent[srcp->varp()].push_back(copies.size());
            wholeWrites.insert(dstp);
            copies.push_back({assignp, dstp, srcp, std::move(reversedSizes)});
        });
        if (copies.empty()) return;
        for (size_t pos = 0; pos < m_arrayOrder.size(); ++pos) {
            for (const size_t edge : adjacent[m_arrayOrder[pos]]) {
                const auto& copy = copies[edge];
                for (AstVar* const netp : {copy.srcp->varp(), copy.dstp->varp()}) {
                    addResolvedArray(netp);
                }
            }
        }
        std::map<AstVar*, std::set<ArrayIndex>> indices;
        std::vector<std::pair<AstVar*, ArrayIndex>> places;
        std::set<AstVar*> opaque;
        rootp->foreach([&](AstNodeVarRef* refp) {
            AstVar* const varp = refp->varp();
            if (!m_resolvedArrays.count(varp)) return;
            if ((varp->isIO() && m_resolvedArrays.at(varp).elements.empty()) || varp->isForceable()
                || varp->valuep() || varp->isPullup() || varp->isPulldown())
                opaque.insert(varp);
            const ArrayIndex index = constantArrayIndex(refp);
            if (!index.empty()) {
                if (indices[varp].insert(index).second) places.emplace_back(varp, index);
            } else if (refp->access().isWriteOrRW() && !wholeWrites.count(refp)) {
                opaque.insert(varp);
            }
        });
        std::vector<AstVar*> work{opaque.begin(), opaque.end()};
        for (size_t pos = 0; pos < work.size(); ++pos) {
            // Keep the storage backing a projected output even when its whole-array
            // copy must stay intact. The scalar pins already reference these elements.
            const auto found = m_resolvedArrays.find(work[pos]);
            if (found != m_resolvedArrays.end() && found->second.elements.empty()) {
                m_resolvedArrays.erase(found);
            }
            for (const size_t edge : adjacent[work[pos]]) {
                const auto& copy = copies[edge];
                for (AstVar* const netp : {copy.srcp->varp(), copy.dstp->varp()}) {
                    if (opaque.insert(netp).second) work.push_back(netp);
                }
            }
        }
        for (size_t pos = 0; pos < places.size(); ++pos) {
            const auto place = places[pos];
            if (opaque.count(place.first)) continue;
            for (const size_t edge : adjacent[place.first]) {
                const auto& copy = copies[edge];
                AstVar* const otherp
                    = place.first == copy.srcp->varp() ? copy.dstp->varp() : copy.srcp->varp();
                const ArrayIndex other = correspondingIndex(place.second, copy.reversedSizes);
                if (indices[otherp].insert(other).second) places.emplace_back(otherp, other);
            }
        }
        for (const auto& copy : copies) {
            if (opaque.count(copy.dstp->varp()) || !m_resolvedArrays.count(copy.dstp->varp()))
                continue;
            for (const ArrayIndex& index : indices[copy.dstp->varp()]) {
                auto* const assignp
                    = VN_AS(copy.assignp->cloneType(
                                selectArrayElement(copy.dstp->cloneTree(false), index),
                                selectArrayElement(copy.srcp->cloneTree(false),
                                                   correspondingIndex(index, copy.reversedSizes))),
                            AssignW);
                if (copy.assignp->strengthSpecp()) {
                    assignp->strengthSpecp(copy.assignp->strengthSpecp()->cloneTree(false));
                }
                copy.assignp->addNextHere(assignp);
            }
            VL_DO_DANGLING(copy.assignp->unlinkFrBack()->deleteTree(), copy.assignp);
        }
    }

    static bool trackableArrayStore(AstNodeVarRef* refp, AstArraySel* selp) {
        if (!VN_IS(refp, VarRef) || refp->varp()->isForced()) return false;
        AstNode* const lhsp = selp ? static_cast<AstNode*>(selp) : refp;
        const auto* const assp = VN_CAST(lhsp->backp(), NodeAssign);
        if (!assp || !(VN_IS(assp, Assign) || VN_IS(assp, AssignDly)) || assp->timingControlp()
            || assp->lhsp() != lhsp)
            return false;
        if (!selp) {
            // A whole-array reset to constants restores all lanes' stored drive masks.
            return VN_IS(assp->rhsp(), ConsArray)
                   && !assp->rhsp()->exists([](const AstNodeExpr* itemp) {
                          const auto* const constp = VN_CAST(itemp, Const);
                          return !VN_IS(itemp, ConsArray) && (!constp || constp->num().hasZ());
                      });
        }
        // The data and enable writes must select the same lane. An unpacked source
        // can also need an enable port through a different module boundary.
        if (selp->fromp() != refp || !selp->bitp()->isPure() || !assp->rhsp()->isPure())
            return false;
        bool supported = true;
        forEachDriveOperand(assp->rhsp(), [&](AstNodeExpr* operandp) {
            if (VN_IS(operandp, ArraySel)) supported = false;
        });
        return supported;
    }

    // Project complete, fixed-size output arrays onto scalar port connections.
    // The original array remains available for reads in its declaring instance.
    void prepareArrayOutputPorts(AstNetlist* rootp, const std::unordered_set<AstVar*>& needed) {
        struct Connection final {
            AstPin* pinp;
            ArrayIndex reversedSizes;
        };
        struct Output final {
            std::vector<Connection> pins;
            std::set<ArrayIndex> indices;
            size_t wholeWrites = 0;
            bool opaque = false;
            bool needsResolution = false;
            bool stored = false;
        };
        std::map<AstVar*, Output> outputs;
        std::vector<AstVar*> order;
        rootp->foreach([&](AstPin* pinp) {
            AstVar* const portp = pinp->modVarp();
            if (!portp || !portp->declDirection().isOutput()
                || (!portp->varType().isPlainNet() && !portp->varType().isPort()
                    && portp->varType() != VVarType::VAR)
                || !VN_IS(portp->dtypep()->skipRefp(), UnpackArrayDType))
                return;
            Output& output = outputs[portp];
            if (output.pins.empty()) order.push_back(portp);
            output.pins.push_back({pinp, {}});
            output.needsResolution |= needed.count(portp) != 0;
            if (!pinp->exprp()) return;
            const AstVarRef* const refp = VN_CAST(pinp->exprp(), VarRef);
            if (!refp || (refp->varp()->isIO() && !refp->varp()->declDirection().isOutput())
                || refp->varp()->isForceable() || refp->varp()->isForced()
                || refp->varp()->isPullup() || refp->varp()->isPulldown()) {
                output.opaque = true;
                return;
            }
            output.needsResolution |= needed.count(refp->varp()) != 0;
            output.pins.back().reversedSizes
                = reversedDimensions(portp->dtypep(), refp->dtypep(), true);
            if (output.pins.back().reversedSizes.empty()) output.opaque = true;
        });
        // A primary output has no parent pin. It still receives the scalar
        // connections forwarded from its children and retains its public array.
        rootp->foreach([&](AstVar* varp) {
            if (varp->isPrimaryIO() && varp->declDirection().isOutput()
                && VN_IS(varp->dtypep()->skipRefp(), UnpackArrayDType)
                && outputs.emplace(varp, Output{}).second) {
                order.push_back(varp);
                outputs.at(varp).needsResolution = needed.count(varp) != 0;
            }
        });
        if (outputs.empty()) return;
        rootp->foreach([&](AstNodeAssign* assp) {
            if (!(VN_IS(assp, Assign) || VN_IS(assp, AssignDly))) return;
            const auto* const selp = VN_CAST(assp->lhsp(), ArraySel);
            const auto* const refp = selp ? VN_CAST(selp->fromp(), VarRef) : nullptr;
            if (!refp || !isOutputVariable(refp->varp())) return;
            const auto it = outputs.find(refp->varp());
            const auto* const cp = VN_CAST(assp->rhsp(), Const);
            if (it != outputs.end() && it->second.needsResolution && !(cp && !cp->num().hasZ())
                && !V3Tristate::isDrivenResult(assp->rhsp()))
                it->second.stored = true;
        });
        rootp->foreach([&](AstNodeVarRef* refp) {
            const auto it = outputs.find(refp->varp());
            if (it == outputs.end() || it->second.opaque) return;
            if ((VN_IS(refp, VarXRef) && refp->access().isWriteOrRW()) || refp->varp()->isForced()
                || refp->varp()->isForceable() || refp->varp()->valuep()
                || refp->varp()->isPullup() || refp->varp()->isPulldown()) {
                it->second.opaque = true;
            } else if (refp->access().isWriteOrRW()) {
                if (it->second.stored) {
                    if (!trackableArrayStore(refp, VN_CAST(refp->backp(), ArraySel)))
                        it->second.opaque = true;
                    return;
                }
                const ArrayIndex index = constantArrayIndex(refp);
                AstNode* targetp = refp;
                while (VN_IS(targetp->backp(), ArraySel) || VN_IS(targetp->backp(), Sel)) {
                    targetp = targetp->backp();
                }
                if (index.empty() && targetp == refp && VN_IS(targetp->backp(), Pin)) {
                    ++it->second.wholeWrites;
                } else if (index.empty()
                           || !(VN_IS(targetp->backp(), Pin)
                                || VN_IS(targetp->backp(), AssignW))) {
                    it->second.opaque = true;
                } else {
                    if (const AstPin* const pinp = VN_CAST(targetp->backp(), Pin)) {
                        // A packed output can import a drive enable after the array use
                        // analysis, including from another instance of its module.
                        it->second.needsResolution |= pinp->modVarp() && canHoldZ(pinp->modVarp());
                    }
                    it->second.indices.emplace(index);
                }
            }
        });
        // Flatten children first so their scalar outputs can continue through wrapper ports.
        std::stable_sort(order.begin(), order.end(), [](AstVar* lhs, AstVar* rhs) {
            return findParentModule(lhs)->level() > findParentModule(rhs)->level();
        });
        for (AstVar* const varp : order) {
            Output& output = outputs.at(varp);
            if (output.stored && !output.opaque) {
                const auto* const arrp = VN_AS(varp->dtypep()->skipRefp(), UnpackArrayDType);
                if (!arrp->subDTypep()->skipRefp()->isIntegralOrPacked()) continue;
                for (int i = 0; i < arrp->elementsConst(); ++i)
                    output.indices.emplace(ArrayIndex{i});
                output.needsResolution = true;
            }
            if (output.opaque || output.wholeWrites || output.indices.empty()
                || !output.needsResolution)
                continue;
            AstNodeDType* dtp = varp->dtypep()->skipRefp();
            size_t remaining = output.indices.size();
            while (const auto* const arrayp = VN_CAST(dtp, UnpackArrayDType)) {
                if (remaining % arrayp->elementsConst()) break;
                remaining /= arrayp->elementsConst();
                dtp = arrayp->subDTypep()->skipRefp();
            }
            if (remaining != 1 || !dtp->isIntegralOrPacked()) continue;

            AstVar* maskp = nullptr;
            if (output.stored) {
                maskp = new AstVar{varp->fileline(), VVarType::MODULETEMP,
                                   varp->name() + "__VstoredArrayEn", varp->dtypep()};
                AstNodeModule* const modp = findParentModule(varp);
                modp->addStmtsp(maskp);
                if (v3Global.opt.vpi() && varp->isSigUserRWPublic()) {
                    // A deposit supplies the selected data bits until the next procedural write.
                    maskp->sigUserRWPublic(true);
                    maskp->vpiDriveTargetp(varp);
                    v3Global.setUsesVpiDeposits();
                }
                m_storedArrayMasks.emplace(varp, maskp);
                modp->addStmtsp(new AstInitialStatic{
                    varp->fileline(),
                    new AstAssign{varp->fileline(),
                                  new AstVarRef{varp->fileline(), maskp, VAccess::WRITE},
                                  newArrayMask(varp->dtypep(), true)}});
            } else {
                addResolvedArray(varp);
            }
            for (const ArrayIndex& index : output.indices) {
                string name = varp->name() + "__VtriElement";
                for (const int sub : index) name += "_" + cvtToStr(sub);
                const VVarType type = isOutputVariable(varp) ? VVarType::VAR : VVarType::WIRE;
                AstVar* const scalarp = new AstVar{varp->fileline(), type, name, dtp};
                scalarp->declTyped(varp->isDeclTyped());
                if (!varp->isPrimaryIO()) {
                    scalarp->varType2Out();
                    scalarp->declDirection(VDirection::OUTPUT);
                }
                findParentModule(varp)->addStmtsp(scalarp);
                if (maskp) {
                    FileLine* const fl = varp->fileline();
                    const auto read = [&](AstVar* arrayp) {
                        return selectArrayElement(new AstVarRef{fl, arrayp, VAccess::READ}, index);
                    };
                    findParentModule(varp)->addStmtsp(new AstAlways{
                        new AstAssignW{fl, new AstVarRef{fl, scalarp, VAccess::WRITE},
                                       new AstBufIf1{fl, read(maskp), read(varp)}}});
                } else {
                    ResolvedArray& array = m_resolvedArrays.at(varp);
                    array.elements.emplace(index, scalarp);
                    array.variableElements.emplace(index);
                    m_arrayElementEnables.emplace(scalarp, nullptr);
                }
                for (const Connection& connection : output.pins) {
                    AstPin* const pinp = connection.pinp;
                    AstNodeExpr* actualp = VN_CAST(pinp->exprp(), VarRef);
                    if (actualp) {
                        const ArrayIndex actualIndex
                            = correspondingIndex(index, connection.reversedSizes);
                        const auto parent = outputs.find(VN_AS(actualp, VarRef)->varp());
                        if (parent != outputs.end()) {
                            parent->second.indices.emplace(actualIndex);
                            parent->second.needsResolution = true;
                        }
                        actualp = selectArrayElement(actualp->cloneTree(false), actualIndex);
                    }
                    AstPin* const scalarPinp
                        = new AstPin{pinp->fileline(), pinp->pinNum(), name, actualp};
                    scalarPinp->modVarp(scalarp);
                    pinp->addNextHere(scalarPinp);
                }
            }
            for (const Connection& connection : output.pins) {
                AstPin* const pinp = connection.pinp;
                if (const AstVarRef* const refp = VN_CAST(pinp->exprp(), VarRef)) {
                    const auto parent = outputs.find(refp->varp());
                    if (parent != outputs.end() && !parent->second.opaque) {
                        UASSERT_OBJ(parent->second.wholeWrites, pinp,
                                    "Uncounted array port driver");
                        --parent->second.wholeWrites;
                    }
                }
                VL_DO_DANGLING(pinp->unlinkFrBack()->deleteTree(), pinp);
            }
        }
    }

    // A numeric consumer uses the data bits without forwarding the drive mask.
    static bool consumesArrayData(const AstNodeVarRef* refp) {
        const AstNodeExpr* exprp = refp;
        while (const AstNodeExpr* const parentp = VN_CAST(exprp->backp(), NodeExpr)) {
            if (VN_IS(parentp, Xor) || VN_IS(parentp, Add) || VN_IS(parentp, Sub)
                || VN_IS(parentp, Mul))
                return true;
            if (const auto* const selp = VN_CAST(parentp, ArraySel)) {
                if (selp->fromp() != exprp) return false;
            } else if (const auto* const selp = VN_CAST(parentp, Sel)) {
                if (selp->fromp() != exprp) return false;
            } else if (!(VN_IS(parentp, Concat) || VN_IS(parentp, Extend)
                         || VN_IS(parentp, ExtendS))) {
                return false;
            }
            exprp = parentp;
        }
        return false;
    }

    std::unordered_set<AstVar*> arrayDriveUses(AstNetlist* rootp) {
        // Only split arrays on a wiring path which may carry or observe high impedance.
        if (!rootp->exists([](const AstNodeVarRef* refp) {
                return refp->access().isWriteOrRW() && VN_IS(refp->backp(), ArraySel)
                       && VN_IS(refp->dtypep()->skipRefp(), UnpackArrayDType);
            }))
            return {};
        using Edges = std::unordered_map<AstVar*, std::vector<AstVar*>>;
        Edges readers, writers;
        std::unordered_set<AstVar*> sampledOutputs;
        const auto recordWriter = [](AstNodeVarRef* refp) {
            AstVar* const varp = refp->varp();
            if (VN_IS(refp, VarRef) && !refp->access().isRW() && !varp->isInput()
                && (!varp->isNet() || !(varp->user2Or(U2_ARRAY_WIRING) & U2_ARRAY_WIRING)))
                refp->user2Or(U2_ARRAY_WIRING);
        };
        std::vector<AstVar*> floating, observed;
        std::unordered_set<AstVar*> written;
        const auto connect = [&](AstVar* srcp, AstVar* dstp) {
            readers[srcp].push_back(dstp);
            writers[dstp].push_back(srcp);
        };
        const auto drive = [&](AstVar* dstp, AstNodeExpr* valuep, bool sampled = false) {
            forEachDriveOperand(valuep, [&](AstNodeExpr* operandp) {
                if (AstNodeVarRef* const refp = arrayBasep(operandp)) {
                    connect(refp->varp(), dstp);
                    if (refp->access().isReadOnly()) refp->user2Or(U2_ARRAY_WIRING);
                    if (sampled && VN_IS(operandp, ArraySel)) sampledOutputs.insert(dstp);
                } else if (const AstConst* const cp = VN_CAST(operandp, Const)) {
                    if (cp->num().hasZ()) floating.push_back(dstp);
                } else if (!VN_IS(operandp, CReset) && !V3Tristate::isDrivenResult(operandp)) {
                    floating.push_back(dstp);
                }
            });
        };
        rootp->foreach([&](AstNodeAssign* assignp) {
            assignp->lhsp()->foreach([&](AstNodeVarRef* refp) {
                if (!refp->access().isWriteOrRW()) return;
                AstVar* const dstp = refp->varp();
                if (refp == assignp->lhsp()) written.insert(dstp);
                const auto* const contp = VN_CAST(assignp, AssignW);
                if ((contp && contp->strengthSpecp()) || dstp->isWiredNet()) {
                    floating.push_back(dstp);
                }
                if (VN_IS(assignp, AssignForce)) observed.push_back(dstp);
                const bool stored = VN_IS(assignp, Assign) || VN_IS(assignp, AssignDly);
                if (stored || (contp && !contp->strengthSpecp() && !contp->timingControlp()))
                    recordWriter(refp);
                drive(dstp, assignp->rhsp(),
                      stored && isOutputVariable(dstp)
                          && VN_IS(dstp->dtypep()->skipRefp(), UnpackArrayDType));
            });
        });
        rootp->foreach([&](AstPin* pinp) {
            AstVar* const portp = pinp->modVarp();
            AstNodeExpr* const exprp = VN_CAST(pinp->exprp(), NodeExpr);
            if (!portp) return;
            // A resolved output net can import a driver from its parent. A child
            // input connected to it may therefore require a separate enable.
            if (portp->isPlainOutputNet() && canHoldZ(portp)) floating.push_back(portp);
            if (portp->isInput() && exprp) {
                drive(portp, exprp);
            } else if (portp->isInput() || portp->declDirection().isInout()) {
                floating.push_back(portp);
            }
            if (!exprp || !portp->declDirection().isWritable()) return;
            exprp->foreach([&](AstNodeVarRef* refp) {
                if (!refp->access().isWriteOrRW()) return;
                if (exprp == refp) written.insert(refp->varp());
                if (portp->declDirection().isOutput()) recordWriter(refp);
                connect(portp, refp->varp());
            });
        });
        for (const auto& entry : readers) {
            AstVar* const varp = entry.first;
            if (varp->isNet() && !varp->isInput()
                && varp->dtypep()->skipRefp()->isIntegralOrPacked() && !written.count(varp)) {
                floating.push_back(varp);
            }
        }
        rootp->foreach([&](AstPull* pullp) {
            pullp->lhsp()->foreach([&](AstNodeVarRef* refp) { floating.push_back(refp->varp()); });
        });
        const auto follow = [&](std::vector<AstVar*>& work, const Edges& edges) {
            std::unordered_set<AstVar*> seen;
            for (size_t pos = 0; pos < work.size(); ++pos) {
                AstVar* const varp = work[pos];
                if (!seen.insert(varp).second) continue;
                const auto it = edges.find(varp);
                if (it != edges.end())
                    work.insert(work.end(), it->second.begin(), it->second.end());
            }
            return seen;
        };
        const auto carries = follow(floating, readers);
        rootp->foreach([&](AstNodeBiop* cmpp) {
            if (!VN_IS(cmpp, EqCase) && !VN_IS(cmpp, NeqCase)) return;
            const auto* const cp = VN_CAST(cmpp->lhsp(), Const);
            if ((cp && cp->num().hasZ()) || cmpp->exists([&](const AstNodeVarRef* refp) {
                    return carries.count(refp->varp()) != 0;
                })) {
                cmpp->foreach([&](AstNodeVarRef* refp) { observed.push_back(refp->varp()); });
            }
        });
        auto needed = follow(observed, writers);
        // A projected array can feed a procedural output that only supplies two-state
        // computations. Trace consumers across assignments and ports. Any unresolved
        // driver, externally observable declaration, or other read requires its mask.
        std::vector<AstVar*> work{sampledOutputs.begin(), sampledOutputs.end()};
        if (!work.empty()) {
            const auto users = follow(work, readers);
            std::vector<AstVar*> sinks;
            for (AstVar* const varp : users) {
                if (needed.count(varp) || varp->isPrimaryIO() || varp->isSigPublic()
                    || varp->isSigUserRdPublic() || varp->isSigUserRWPublic()
                    || varp->isReadByDpi() || varp->isWrittenByDpi() || varp->isForceable()
                    || varp->isForced() || varp->isWiredNet() || varp->isPullup()
                    || varp->isPulldown() || varp->hasStrengthAssignment()
                    || (varp->isNet() && varp->valuep()) || readsResolvedPort(varp)
                    || varp->isFuncLocal() || !VN_IS(findParentModule(varp), Module))
                    sinks.push_back(varp);
            }
            rootp->foreach([&](AstNodeVarRef* refp) {
                if (users.count(refp->varp()) && !(refp->user2() & U2_ARRAY_WIRING)
                    && !(refp->access().isReadOnly() && consumesArrayData(refp)))
                    sinks.push_back(refp->varp());
            });
            const auto live = follow(sinks, writers);
            for (AstVar* const varp : sampledOutputs) {
                if (!live.count(varp)) m_valueOnlyOutputs.insert(varp);
            }
        }
        needed.insert(carries.begin(), carries.end());
        return needed;
    }

    void prepareArrayElements(AstNetlist* rootp) {
        const auto needed = arrayDriveUses(rootp);
        prepareArrayOutputPorts(rootp, needed);
        const auto addElement = [&](AstArraySel* selp) {
            AstNodeVarRef* const refp = arrayBasep(selp);
            if (!refp || !refp->access().isWriteOrRW()) return;
            AstVar* const varp = refp->varp();
            if (!(varp->isNet() || varp->varType() == VVarType::VAR || varp->isPrimaryIO())
                || (varp->isIO() && !(varp->isPrimaryIO() && varp->declDirection().isOutput()))
                || varp->isForceable() || varp->valuep()
                || !selp->dtypep()->skipRefp()->isIntegralOrPacked())
                return;
            const ArrayIndex index = constantArrayIndex(refp);
            if (index.empty()) return;
            addResolvedArray(varp);
            if (!varp->isNet()) m_resolvedArrays.at(varp).variableElements.insert(index);
        };
        rootp->foreach([&](AstPin* pinp) {
            AstVar* const portp = pinp->modVarp();
            if (portp && portp->declDirection().isWritable() && canHoldZ(portp))
                pinp->foreach(addElement);
        });
        // A continuous assignment may drive a whole element or only a packed slice.
        rootp->foreach([&](AstAssignW* assignp) {
            assignp->lhsp()->foreach([&](AstArraySel* selp) {
                const AstNodeVarRef* const refp = arrayBasep(selp);
                if (refp && needed.count(refp->varp())) addElement(selp);
            });
        });
        if (m_resolvedArrays.empty()) return;
        expandArrayCopies(rootp);
        // Pull terminals acquire write access later in visit(AstPull).
        rootp->foreach([&](AstPull* pullp) {
            AstNodeExpr* lhsp = pullp->lhsp();
            while (AstSel* const selp = VN_CAST(lhsp, Sel)) lhsp = selp->fromp();
            if (!VN_IS(lhsp, ArraySel)) return;
            AstNodeVarRef* const basep = arrayBasep(lhsp);
            if (basep && m_resolvedArrays.count(basep->varp())) basep->access(VAccess::WRITE);
        });
        std::vector<std::pair<AstNodeVarRef*, ArrayIndex>> refs;
        rootp->foreach([&](AstNodeVarRef* refp) {
            const auto it = m_resolvedArrays.find(refp->varp());
            if (it == m_resolvedArrays.end() || !refp->access().isWriteOrRW()) return;
            const ArrayIndex indices = constantArrayIndex(refp);
            if (!indices.empty()) {
                // Disjoint variable elements retain their procedural storage.
                // A blocking write must be visible to a dynamic read immediately.
                if (!refp->varp()->isNet() && !it->second.variableElements.count(indices)) return;
                refs.emplace_back(refp, indices);
            } else {
                m_resolvedArrays.erase(it);
            }
        });
        for (const auto& reference : refs) {
            AstNodeVarRef* const refp = reference.first;
            AstVar* const varp = refp->varp();
            const auto it = m_resolvedArrays.find(varp);
            if (it == m_resolvedArrays.end()) continue;
            const ArrayIndex& indices = reference.second;
            AstNodeExpr* selp = refp;
            string name = varp->name() + "__VtriElement";
            for (const int index : indices) {
                selp = VN_AS(selp->backp(), ArraySel);
                name += "_" + cvtToStr(index);
            }
            AstNodeExpr* targetp = selp;
            while (AstSel* const partp = VN_CAST(targetp->backp(), Sel)) {
                if (partp->fromp() != targetp) break;
                targetp = partp;
            }
            const bool force
                = VN_IS(targetp->backp(), AssignForce) || VN_IS(targetp->backp(), Release);
            if (force && !varp->isNet() && !varp->isIO()) {
                // Force the observable storage while the scalar driver keeps its underlying value.
                if (AstRelease* const releasep = VN_CAST(targetp->backp(), Release)) {
                    releasep->continuouslyDriven(true);
                }
                continue;
            }
            AstVar*& elementp = it->second.elements[indices];
            if (!elementp) {
                elementp = new AstVar{varp->fileline(), varp->varType(), name, selp->dtypep()};
                findParentModule(varp)->addStmtsp(elementp);
                m_arrayElementEnables.emplace(elementp, nullptr);
            }
            if (force) elementp->setForcedByCode();
            refp->unlinkFrBack();
            refp->varp(elementp);
            refp->name(elementp->name());
            selp->replaceWith(refp);
            VL_DO_DANGLING(selp->deleteTree(), selp);
        }
    }

    AstVar* arrayMaskp(AstVar* varp) {
        const auto stored = m_storedArrayMasks.find(varp);
        AstVar* maskp;
        if (stored != m_storedArrayMasks.end()) {
            maskp = stored->second;
        } else {
            const auto it = m_resolvedArrays.find(varp);
            if (it == m_resolvedArrays.end()) return nullptr;
            AstVar*& resolvedMaskp = it->second.maskp;
            if (!resolvedMaskp) {
                resolvedMaskp = new AstVar{varp->fileline(), VVarType::MODULETEMP,
                                           varp->name() + "__VtriElementEn", varp->dtypep()};
                findParentModule(varp)->addStmtsp(resolvedMaskp);
                for (const auto& element : it->second.elements) {
                    if (readsResolvedPort(element.second)) {
                        m_hierReads.emplace(element.second, HierRead{});
                        hierSenseEnablep(element.second);
                    }
                }
            }
            maskp = resolvedMaskp;
        }
        return maskp;
    }

    AstNodeExpr* arrayReadEnablep(AstArraySel* selp) {
        AstNodeVarRef* const refp = arrayBasep(selp);
        if (!refp) return nullptr;
        AstVar* const varp = refp->varp();
        AstVar* const maskp = arrayMaskp(varp);
        if (!maskp) return nullptr;
        AstArraySel* const readp = selp->cloneTreePure(false);
        AstNodeVarRef* const maskRefp = arrayBasep(readp);
        maskRefp->varp(maskp);
        maskRefp->name(maskp->name());
        return readp;
    }
    AstNodeExpr* newArrayMask(AstNodeDType* dtp, bool driven) {
        if (const auto* const arrayp = VN_CAST(dtp->skipRefp(), UnpackArrayDType)) {
            return new AstConsArray{dtp->fileline(), dtp,
                                    newArrayMask(arrayp->subDTypep(), driven)};
        }
        return newAllZerosOrOnes(dtp, driven);
    }
    void recordArrayForce(AstNodeExpr* lhsp, AstNode* tailp) {
        AstNodeVarRef* const basep = forceBasep(lhsp);
        if (basep && m_arrayElementEnables.count(basep->varp())) {
            m_arrayForceSites[basep->varp()].push_back({tailp, VN_CAST(basep, VarXRef)});
        }
    }

    void connectArrayElements() {
        for (AstVar* const varp : m_arrayOrder) {
            const auto it = m_resolvedArrays.find(varp);
            if (it == m_resolvedArrays.end()) continue;
            const ResolvedArray& array = it->second;
            AstNodeModule* const modp = findParentModule(varp);
            FileLine* const fl = varp->fileline();
            AstConsArray* const maskp
                = array.maskp ? VN_AS(newArrayMask(varp->dtypep(), !varp->isNet()), ConsArray)
                              : nullptr;
            std::map<ArrayIndex, AstConsArray*> prefixes;
            for (const auto& element : array.elements) {
                AstVar* const netp = element.second;
                AstNodeExpr* lhsp = new AstVarRef{fl, varp, VAccess::WRITE};
                AstConsArray* rowp = maskp;
                ArrayIndex prefix;
                for (const int index : element.first) {
                    lhsp = new AstArraySel{fl, lhsp, index};
                    prefix.push_back(index);
                    if (maskp && prefix.size() < element.first.size()) {
                        AstConsArray*& subp = prefixes[prefix];
                        if (!subp) {
                            subp = VN_AS(newArrayMask(lhsp->dtypep(), !varp->isNet()), ConsArray);
                            rowp->valuep(index, subp);
                        }
                        rowp = subp;
                    }
                }
                modp->addStmtsp(new AstAlways{
                    new AstAssignW{fl, lhsp, new AstVarRef{fl, netp, VAccess::READ}}});
                const auto ref = [&](AstVar* targetp, VAccess access,
                                     const AstVarXRef* pathp) -> AstNodeVarRef* {
                    if (pathp)
                        return newVarXRef(fl, targetp, pathp->dotted(), access,
                                          pathp->inlinedDots());
                    return new AstVarRef{fl, targetp, access};
                };
                const auto enable = [&](const AstVarXRef* pathp) -> AstNodeExpr* {
                    AstVar* signalp = m_arrayElementEnables.at(netp);
                    if (!signalp) return newAllZerosOrOnes(netp, true);
                    if (readsResolvedPort(netp)) signalp = m_hierReads.at(netp).senseEnp;
                    return readEnableWithPulls(netp, ref(signalp, VAccess::READ, pathp));
                };
                if (rowp) rowp->valuep(element.first.back(), enable(nullptr));
                const auto sites = m_arrayForceSites.find(netp);
                if (sites == m_arrayForceSites.end()) continue;
                // An indexed read immediately after a force or release must see the resolved data
                // and enable.
                for (const ArrayForceSite& site : sites->second) {
                    const auto target = [&](AstVar* dstp) {
                        return selectArrayElement(ref(dstp, VAccess::WRITE, site.pathp),
                                                  element.first);
                    };
                    site.tailp->addNextHere(
                        new AstAssign{fl, target(varp), ref(netp, VAccess::READ, site.pathp)});
                    if (rowp)
                        site.tailp->addNextHere(
                            new AstAssign{fl, target(array.maskp), enable(site.pathp)});
                }
            }
            if (maskp)
                modp->addStmtsp(new AstAlways{
                    new AstAssignW{fl, new AstVarRef{fl, array.maskp, VAccess::WRITE}, maskp}});
        }
    }

    AstNodeExpr* getEnExprBasedOnOriginalp(AstNodeExpr* const nodep) {
        if (AstArraySel* const selp = VN_CAST(nodep, ArraySel)) {
            if (AstNodeExpr* const enp = arrayReadEnablep(selp)) return enp;
        }
        if (AstVarRef* const varrefp = VN_CAST(nodep, VarRef)) {
            // Reading a two-state variable always contributes a driven bit, including
            // automatic subroutine arguments that have no persistent enable signal.
            if (!canHoldZ(varrefp->varp())) return newAllZerosOrOnes(nodep, true);
            const auto snapshot = m_snapshotMasks.find(varrefp->varp());
            if (snapshot != m_snapshotMasks.end()) {
                return new AstVarRef{nodep->fileline(), snapshot->second, VAccess::READ};
            }
            const auto it = m_aliasMasks.find(varrefp->varp());
            if (it != m_aliasMasks.end()) {
                return new AstVarRef{nodep->fileline(), it->second, VAccess::READ};
            }
            // Variables, including output variables, retain their own stored value.
            // Without a Z driver, a read inside the declaring module is always driven.
            AstVar* const varp = varrefp->varp();
            if (((varp->varType() == VVarType::VAR && !varp->isIO()) || isOutputVariable(varp))
                && findParentModule(varp) == m_modp && !m_tgraph.isTristate(varp)
                && !hasHierVariableDriver(varp) && !m_forceEnVars.count(varp)) {
                return newAllZerosOrOnes(nodep, true);
            }
            return readEnableWithPulls(varrefp->varp(), newEnVarRefp(varrefp));
        } else if (AstVarXRef* const xrefp = VN_CAST(nodep, VarXRef)) {
            return hierReadEnablep(xrefp);
        } else if (AstConst* const constp = VN_CAST(nodep, Const)) {
            return getNonZConstp(constp);
        } else if (VN_IS(nodep, And) || VN_IS(nodep, Or) || VN_IS(nodep, LogAnd)
                   || VN_IS(nodep, LogOr)) {
            // Bitwise and logical AND/OR can produce 0, 1 or X, even when an operand is Z
            // (IEEE 1800-2023 11.4.7 and 11.4.8).
            return newAllZerosOrOnes(nodep, true);
        } else if (AstExtend* const extendp = VN_CAST(nodep, Extend)) {
            // Extend inserts 0 at the beginning. 0 in __en variable means that this bit equals z,
            // so in order to preserve the value of the original AstExtend node we should insert 1
            // instead of 0. To extend __en expression we have to negate its lhsp() and then negate
            // whole extend.

            // Unlink lhsp before copying to save unnecessary copy of lhsp
            AstNodeExpr* const lhsp = extendp->lhsp()->unlinkFrBack();
            AstExtend* const enExtendp = extendp->cloneTree(false);
            extendp->lhsp(lhsp);
            AstNodeExpr* const enLhsp = getEnExprBasedOnOriginalp(lhsp);
            if (!enLhsp) {
                VL_DO_DANGLING(enExtendp->deleteTree(), enExtendp);
                return nullptr;
            }
            enExtendp->lhsp(new AstNot{enLhsp->fileline(), enLhsp});
            return new AstNot{enExtendp->fileline(), enExtendp};
        } else if (AstSel* const selp = VN_CAST(nodep, Sel)) {
            AstNodeExpr* const fromp = selp->fromp()->unlinkFrBack();
            AstSel* const enSelp = selp->cloneTree(false);
            selp->fromp(fromp);
            AstNodeExpr* const enFromp = getEnExprBasedOnOriginalp(fromp);
            if (!enFromp) {
                VL_DO_DANGLING(enSelp->deleteTree(), enSelp);
                return nullptr;
            }
            enSelp->fromp(enFromp);
            return enSelp;
        } else {
            nodep->v3warn(E_UNSUPPORTED,
                          "Unsupported tristate construct: " << nodep->prettyTypeNameQ()
                                                             << " in function " << __func__);
            return nullptr;
        }
    }
    AstVar* getCreateOutVarp(AstVar* invarp, bool isTop) {
        // Return the master __out for the specified input variable
        if (!m_varAux(invarp).outVarp) {
            AstVar* const newp
                = new AstVar{invarp->fileline(), isTop ? VVarType::VAR : VVarType::MODULETEMP,
                             invarp->name() + "__out", invarp};
            // Inherited VDirection::OUTPUT
            UINFO(9, "       newout " << newp);
            modAddStmtp(invarp, newp);
            m_varAux(invarp).outVarp = newp;  // find outvar given invarp
        }
        return m_varAux(invarp).outVarp;
    }
    AstVar* getCreateUnconnVarp(AstNode* fromp, AstNodeDType* dtypep) {
        AstVar* const newp = new AstVar{fromp->fileline(), VVarType::MODULETEMP,
                                        "__Vtriunconn" + cvtToStr(m_unique++), dtypep};
        UINFO(9, "       newunc " << newp);
        modAddStmtp(newp, newp);
        return newp;
    }

    LhsProjection newLhsProjection(AstNodeExpr* lhsp, AstNodeVarRef* targetp, AstNodeExpr* enp) {
        // LHS concatenations are split before V3Tristate. Clone the remaining LHS expression so
        // the data and enable assignments update the same footprint.
        AstNodeExpr* const newLhsp = lhsp->cloneTreePure(false);
        // user1p carries pass-local enable ownership, not semantic AST state. Sharing those
        // pointers with the projected LHS would leave the clone referring to enable nodes owned
        // by the original assignment.
        newLhsp->foreach([](AstNode* nodep) { nodep->user1p(nullptr); });
        AstNodeVarRef* const newVarrefp = targetp->clonep();
        UASSERT_OBJ(newVarrefp, targetp, "Procedural tristate LHS clone lost variable reference");
        return LhsProjection{newLhsp, newVarrefp, enp};
    }

    void mapInsertLhsVarRef(AstNodeVarRef* nodep) {
        UINFO(9, "    mapInsertLhsVarRef " << nodep);
        AstVar* const keyp = nodep->varp();
        const auto pair = m_lhsmap.emplace(keyp, nullptr);
        if (pair.second) pair.first->second = new RefStrengthVec;
        AstNodeExpr* enLhsp = nullptr;
        AstNodeVarRef* enVarrefp = nullptr;
        AstNodeExpr* enRhsp = nullptr;
        const auto enIt = m_assignEnps.find(m_assignp);
        // A packed aggregate has one bit mask. Preserve procedural write order across its fields.
        const auto* const aggregatep = VN_CAST(keyp->dtypep()->skipRefp(), NodeUOrStructDType);
        const bool canCombineProcedural = !aggregatep || aggregatep->packed();
        const AstNode* const procedurep
            = enIt != m_assignEnps.end() && canCombineProcedural ? m_procedurep : nullptr;
        if (procedurep) {
            LhsProjection projection
                = newLhsProjection(m_assignp->lhsp(), nodep, enIt->second->cloneTreePure(false));
            enLhsp = projection.m_lhsp;
            enVarrefp = projection.m_varrefp;
            enRhsp = projection.m_enp;
        }
        pair.first->second->push_back(RefStrength{nodep, m_assignp, procedurep, enLhsp, enVarrefp,
                                                  enRhsp, m_currentStrength, m_currentDelayp});
    }

    // Place a value in the selected bits and fill the remaining positions with zero.
    static AstNodeExpr* newDeposit(AstSel* selp, AstNodeExpr* valuep) {
        AstNodeExpr* const newp = new AstShiftL{
            selp->fileline(), new AstExtend{selp->fileline(), valuep, selp->fromp()->width()},
            selp->lsbp()->cloneTreePure(false), selp->fromp()->width()};
        return newp;
    }

    void setPullDirection(AstVar* varp, AstPull* pullp) {
        const AstPull* const oldpullp = m_varAux(varp).pullp;
        if (!oldpullp) {
            m_varAux(varp).pullp = pullp;  // save off to indicate the pull direction
        } else {
            if (oldpullp->direction() != pullp->direction()) {
                pullp->v3warn(E_UNSUPPORTED, "Unsupported: Conflicting pull directions.\n"
                                                 << pullp->warnContextPrimary() << '\n'
                                                 << oldpullp->warnOther()
                                                 << "... Location of conflicting pull.\n"
                                                 << oldpullp->warnContextSecondary());
            }
        }
    }

    void setBitPullDirection(AstVar* varp, int bitIndex, int direction) {
        // Set pull direction for a specific bit of a bus.
        // direction: 1 = pullup, 0 = pulldown
        auto& bitPulls = m_varAux(varp).bitPulls;
        auto it = bitPulls.find(bitIndex);
        if (it != bitPulls.end() && it->second != direction) {
            varp->v3warn(E_UNSUPPORTED, "Conflicting pullup/pulldown direction on bit "
                                            << bitIndex << " of " << varp->prettyNameQ());
        }
        bitPulls[bitIndex] = direction;
    }

    void propagatePulls(AstNodeExpr* const targetp, const AuxAstVar& source,
                        const int sourceOffset = 0) {
        if (!source.pullp && source.bitPulls.empty()) return;
        if (const AstNodeStream* const streamp = VN_CAST(targetp, NodeStream)) {
            if (VN_IS(streamp, StreamR)) {
                propagatePulls(streamp->lhsp(), source, sourceOffset);
            } else {
                const int width = streamp->width();
                const int slice
                    = std::min<uint32_t>(VN_AS(streamp->rhsp(), Const)->toUInt(), width);
                AuxAstVar reordered;
                reordered.pullp = source.pullp;
                for (auto it = source.bitPulls.lower_bound(sourceOffset);
                     it != source.bitPulls.end() && it->first < sourceOffset + width; ++it) {
                    const int bit = it->first - sourceOffset;
                    const int start = (bit / slice) * slice;
                    const int bits = std::min(slice, width - start);
                    reordered.bitPulls.emplace(width - start - bits + (bit - start), it->second);
                }
                propagatePulls(streamp->lhsp(), reordered);
            }
            return;
        }
        if (const AstConcat* const concatp = VN_CAST(targetp, Concat)) {
            // The right operand maps to the lower bits of the original port.
            propagatePulls(concatp->rhsp(), source, sourceOffset);
            propagatePulls(concatp->lhsp(), source, sourceOffset + concatp->rhsp()->width());
            return;
        }
        AstNodeExpr* basep = targetp;
        int offset = 0;
        while (const AstSel* const selp = VN_CAST(basep, Sel)) {
            // V3Width normalizes packed indices to zero-based bit offsets and requires
            // constant selection indices on output/inout connections.
            const AstConst* const indexp = VN_AS(selp->lsbp(), Const);
            offset += indexp->toSInt();
            basep = selp->fromp();
        }
        if (VN_IS(basep, ArraySel) || VN_IS(basep, Replicate) || VN_IS(basep, SliceSel)
            || VN_IS(basep, StructSel) || VN_IS(basep, VarXRef)) {
            basep->v3warn(E_UNSUPPORTED, "Unsupported: Pull propagation through port connection: "
                                             << basep->prettyTypeNameQ() << ".");
            basep->user2Or(U2_PULL_UNSUPPORTED);
            return;
        }
        AstVarRef* const refp = VN_AS(basep, VarRef);
        const int bits = targetp->width();
        if (AstPull* const pullp = source.pullp) {
            if (basep == targetp) {
                setPullDirection(refp->varp(), pullp);
            } else {
                for (int i = 0; i < bits; ++i) {
                    setBitPullDirection(refp->varp(), offset + i, pullp->direction());
                }
            }
        }
        for (auto it = source.bitPulls.lower_bound(sourceOffset);
             it != source.bitPulls.end() && it->first < sourceOffset + bits; ++it) {
            setBitPullDirection(refp->varp(), offset + it->first - sourceOffset, it->second);
        }
    }

    AstConst* newPullMask(AstVar* varp) {
        V3Number pulls{varp, varp->width(), 0};
        if (m_varAux(varp).pullp) pulls.setAllBits1();
        for (const auto& bit : m_varAux(varp).bitPulls) pulls.setBit(bit.first, 1);
        return new AstConst{varp->fileline(), pulls};
    }

    AstConst* createPerBitPullConst(AstVar* const varp) {
        // Create a constant with per-bit pull values.
        // Bits without explicit pull retain the whole-variable pull direction.
        // V3Number::setBit silently no-ops if bitIndex exceeds the variable width.
        const auto& bitPulls = m_varAux(varp).bitPulls;
        const AstPull* const pullp = m_varAux(varp).pullp;
        V3Number num{varp, varp->width(), 0};
        if (pullp && pullp->direction() == 1) num.setAllBits1();
        for (const auto& pair : bitPulls) {
            num.setBit(pair.first, pair.second);
        }  // LCOV_EXCL_LINE
        return new AstConst{varp->fileline(), num};
    }

    bool hasPerBitPulls(AstVar* varp) {
        // Note: Not const - m_varAux allocates on access
        return !m_varAux(varp).bitPulls.empty();
    }

    void checkUnhandled(AstNode* nodep) {
        // Check for unsupported tristate constructs. This is not a 100% check.
        // The best way would be to visit the tree again and find any user1p()
        // pointers that did not get picked up and expanded.
        // Keep the specific pull diagnostic instead of diagnosing the same LHS again.
        if (m_alhs && nodep->user1p() && !(nodep->user2() & U2_PULL_UNSUPPORTED)) {
            nodep->v3warn(E_UNSUPPORTED,
                          "Unsupported LHS tristate construct: " << nodep->prettyTypeNameQ());
        }
        // Ignore Var because they end up adjacent to statements
        if ((nodep->op1p() && nodep->op1p()->user1p() && !VN_IS(nodep->op1p(), Var))
            || (nodep->op2p() && nodep->op2p()->user1p() && !VN_IS(nodep->op2p(), Var))
            || (nodep->op3p() && nodep->op3p()->user1p() && !VN_IS(nodep->op3p(), Var))
            || (nodep->op4p() && nodep->op4p()->user1p() && !VN_IS(nodep->op4p(), Var))) {
            nodep->v3warn(E_UNSUPPORTED,
                          "Unsupported tristate construct: " << nodep->prettyTypeNameQ());
        }
    }

    void insertTristates(AstNodeModule* nodep) {
        // Go through all the vars and find any that are outputs without drivers
        // or inouts without high-Z logic and put a 1'bz driver on them and add
        // them to the lhs map so they get expanded correctly.
        const TristateGraph::VarVec vars = m_tgraph.tristateVars();
        for (auto varp : vars) {
            if (!m_tgraph.isTristate(varp)) continue;
            const auto it = m_lhsmap.find(varp);
            if (it != m_lhsmap.end()) {
                if (varp->declDirection().isInput() && !nodep->isTop()
                    && findParentModule(varp) == nodep) {
                    // A driven input net both exports its local drive mask and imports the
                    // resolved mask. Each instance may have a different external driver.
                    AstVar* const enp
                        = new AstVar{varp->fileline(), VVarType::MODULETEMP,
                                     varp->name() + "__VinputDriveEn", varp->dtypep()};
                    enp->varType2Out();
                    nodep->addStmtsp(enp);
                    m_varAux(varp).inputDriveEnp = enp;
                }
                continue;
            }
            // A virtual interface writer updates the stored mask directly.
            if (m_varAux(varp).virtualWrite) continue;
            // This variable is floating, set output enable to always be off on this assign.
            // For pullup/pulldown vars, use pull value with en=0 - the final resolution will
            // apply the pull formula: final = (driven_value & en) | (~en & pull_value)
            UINFO(8, "  Adding driver to var " << varp);
            const AstPull* const pullp = m_varAux(varp).pullp;
            const bool pullValue = pullp && pullp->direction() == 1;
            AstConst* const constp = newAllZerosOrOnes(varp, pullValue);
            AstVarRef* const varrefp = new AstVarRef{varp->fileline(), varp, VAccess::WRITE};
            AstAssignW* const newp = new AstAssignW{varp->fileline(), varrefp, constp};
            UINFO(9, "       newoev " << newp);
            varrefp->user1p(newAllZerosOrOnes(varp, false));  // en=0 for floating/pullup vars
            nodep->addStmtsp(new AstAlways{newp});
            mapInsertLhsVarRef(varrefp);  // insertTristates will convert
            //                               // to a varref to the __out# variable
        }

        // Now go through the lhs driver map and generate the output
        // enable logic for any tristates.
        // Note there might not be any drivers.
        for (AstVar* varp : vars) {  // Use vector instead of m_lhsmap iteration for stability
            const std::map<AstVar*, RefStrengthVec*>::iterator it = m_lhsmap.find(varp);
            if (it == m_lhsmap.end()) continue;
            AstVar* const invarp = it->first;
            RefStrengthVec* refsp = it->second;
            // Figure out if this var needs tristate expanded.
            if (m_tgraph.isTristate(invarp)) {
                // Check if the var is owned by a different module (cross-module reference).
                // For interface vars this is expected; for regular modules it's unsupported.
                AstNodeModule* const ownerModp = findParentModule(invarp);
                const bool isCrossModule = ownerModp && ownerModp != nodep;
                const bool isIfaceTri = isCrossModule && VN_IS(ownerModp, Iface);

                if (isCrossModule && !isIfaceTri) {
                    // Hierarchical writes to non-interface module tri wires are unsupported
                    for (const RefStrength& rs : *refsp) {
                        if (VN_IS(rs.m_varrefp, VarXRef)) {
                            rs.m_varrefp->v3warn(
                                E_UNSUPPORTED,
                                "Unsupported tristate construct: hierarchical driver"
                                " of non-interface tri signal: "
                                    << invarp->prettyNameQ());
                            break;
                        }
                    }
                } else if (isIfaceTri) {
                    // Mark here too, so a net made tristate only by an external 'z driver
                    // still captures a plain cross-hierarchy driver processed later.
                    m_varAux(invarp).ifaceTristate = true;
                    // Interface tristate vars: drivers from different interface instances
                    // must be processed separately. E.g. io_ifc.d and io_ifc_local.d both
                    // target the same AstVar d in the ifc interface, but each instance needs
                    // its own contribution slot. Drivers of one instance share a slot, so
                    // writes from named scopes of one process resolve as one driver.
                    std::map<string, RefStrengthVec> partitions;
                    for (const RefStrength& rs : *refsp) {
                        // Before V3Inline, a driver in another module is a hierarchical reference
                        const AstVarXRef* const xrefp = VN_CAST(rs.m_varrefp, VarXRef);
                        UASSERT_OBJ(
                            xrefp, rs.m_varrefp,
                            "Cross-module interface driver must be a hierarchical reference");
                        UASSERT_OBJ(!xrefp->resolvedDotted().empty(), xrefp,
                                    "Interface driver without a resolved scope path");
                        partitions[xrefp->resolvedDotted()].push_back(rs);
                    }
                    for (auto& kv : partitions) {
                        insertTristatesSignal(nodep, invarp, &kv.second, true, kv.first,
                                              findModportForDotted(nodep, kv.first));
                    }
                } else if (VN_IS(nodep, Iface) && !invarp->isIO()) {
                    // Local driver in an interface module - use contribution mechanism
                    // so it can be combined with any external drivers later. Record that
                    // this interface net is tristate, so a module that drives it across
                    // hierarchy with a plain (non-Z) assign is also routed through the
                    // contribution mechanism (its own graph has no Z to mark it tristate).
                    m_varAux(invarp).ifaceTristate = true;
                    insertTristatesSignal(nodep, invarp, refsp, true, "", nullptr);
                } else {
                    insertTristatesSignal(nodep, invarp, refsp, false, "", nullptr);
                }
            } else {
                UINFO(8, "  NO TRISTATE ON:" << invarp);
            }
            // Delete the map and vector list now that we have expanded it.
            m_lhsmap.erase(invarp);
            VL_DO_DANGLING(delete refsp, refsp);
        }
    }

    struct DriveContribution final {
        AstNodeExpr* m_valuep;  // Value driven on each bit, masked by the driver enable
        AstNodeExpr* m_enablep;  // Bits on which this driver contributes to resolution
        int m_lsb;  // Lowest bit of a static slice, or -1 for a general driver
        int m_width;  // Number of bits in the static slice
    };

    // Parts are in increasing bit order. Limit expression depth on wide buses.
    static AstNodeExpr* concatDriveParts(const std::vector<AstNodeExpr*>& parts, size_t begin,
                                         size_t end) {
        if (end == begin + 1) return parts[begin];
        const size_t middle = begin + (end - begin) / 2;
        return new AstConcat{parts[begin]->fileline(), concatDriveParts(parts, middle, end),
                             concatDriveParts(parts, begin, middle)};
    }

    // Only the assigned bits of each private contribution can reach the resolved net.
    // Missing positions supply zero in both its data and its enable mask.
    static AstNodeExpr* packDriveSlices(FileLine* fl, int width,
                                        const std::vector<const DriveContribution*>& slices,
                                        bool enable) {
        std::vector<AstNodeExpr*> parts;
        int nextBit = 0;
        const auto appendGap = [&](int end) {
            if (nextBit < end) {
                parts.push_back(new AstConst{fl, AstConst::WidthedValue{}, end - nextBit, 0});
            }
        };
        for (const DriveContribution* const slice : slices) {
            appendGap(slice->m_lsb);
            AstNodeExpr* const exprp = enable ? slice->m_enablep : slice->m_valuep;
            parts.push_back(new AstSel{fl, exprp, slice->m_lsb, slice->m_width});
            nextBit = slice->m_lsb + slice->m_width;
        }
        appendGap(width);
        return concatDriveParts(parts, 0, parts.size());
    }

    void aggregateTriSameStrength(AstNodeModule* nodep, AstVar* const varp, AstVar* const envarp,
                                  RefStrengthVec::iterator beginStrength,
                                  RefStrengthVec::iterator endStrength, bool retainStorage) {
        // Group writes to the same procedural driver before combining independent drivers
        // using | to form assignments to varp and envarp.
        struct DriverGroup final {
            const AstNode*
                m_procedurep;  // Procedural block or subroutine owning these assignments
            std::vector<RefStrength*> m_refsp;  // Ordered assignments in this driver
        };
        std::vector<DriverGroup> drivers;
        std::map<const AstNode*, size_t> procedureToDriver;
        AstVar* const invarp = beginStrength->m_varrefp->varp();
        const bool procAssign
            = v3Global.hasAssignDeassign()
              && std::any_of(beginStrength, endStrength, [](const RefStrength& ref) {
                     return VN_IS(ref.m_assignp, AssignCont);
                 });
        for (auto it = beginStrength; it != endStrength; ++it) {
            if (it->m_procedurep) {
                // Writes from any process update the same variable storage (IEEE 1800-2023 6.5).
                const auto* const keyp = invarp->isNet() ? it->m_procedurep : nullptr;
                const auto emplaced = procedureToDriver.emplace(keyp, drivers.size());
                if (!emplaced.second) {
                    drivers[emplaced.first->second].m_refsp.push_back(&*it);
                    continue;
                }
            }  // LCOV_EXCL_LINE -- GCC exception cleanup branch
            drivers.push_back(DriverGroup{it->m_procedurep, {&*it}});
        }

        std::vector<DriveContribution> contributions;
        contributions.reserve(drivers.size());
        for (DriverGroup& driver : drivers) {
            int lsb = -1;
            int width = 0;
            // Create the new LHS data and enable variables for this driver.
            AstVar* newLhsp = invarp;
            if (!retainStorage) {
                newLhsp = new AstVar{varp->fileline(), VVarType::MODULETEMP,
                                     varp->name() + "__out" + cvtToStr(m_unique), varp};
                newLhsp->setDfgTriLowered();
                nodep->addStmtsp(newLhsp);
            }
            FileLine* enableFlp = varp->fileline();
            if (retainStorage) {
                // Warn on overlapping writes to the original variable, once for both data and
                // mask.
                enableFlp = new FileLine{enableFlp};
                enableFlp->warnOff(V3ErrorCode::MULTIDRIVEN, true);
            }
            AstVar* const newEnLhsp
                = new AstVar{enableFlp, VVarType::MODULETEMP,
                             varp->name() + "__en" + cvtToStr(m_unique++), envarp};  // 2-state ok
            newEnLhsp->setDfgTriLowered();
            UINFO(9, "       newenlhsp " << newEnLhsp);
            nodep->addStmtsp(newEnLhsp);

            if (driver.m_procedurep && procAssign) {
                m_procAssignVars.emplace(invarp, ProcAssignStorage{newLhsp, newEnLhsp});
            }

            for (RefStrength* const refStrengthp : driver.m_refsp) {
                AstNodeVarRef* refp = refStrengthp->m_varrefp;

                // When retargeting a VarXRef to a local __out var, the dotted path becomes
                // inconsistent. Replace the VarXRef with a local VarRef.
                if (VN_IS(refp, VarXRef)) {
                    AstVarRef* const localRefp
                        = new AstVarRef{refp->fileline(), newLhsp, VAccess::WRITE};
                    // Preserve ownership of any detached enable tree for the existing end-of-pass
                    // cleanup, regardless of whether this is a procedural driver.
                    localRefp->user1p(refp->user1p());
                    refp->user1p(nullptr);
                    refp->replaceWith(localRefp);
                    VL_DO_DANGLING(pushDeletep(refp), refp);
                    refp = localRefp;
                    refStrengthp->m_varrefp = localRefp;
                } else {
                    refp->varp(newLhsp);
                }

                if (driver.m_procedurep) {
                    UASSERT_OBJ(refStrengthp->m_assignp, refp,
                                "Procedural tristate driver without assignment");
                    UASSERT_OBJ(refStrengthp->m_enLhsp && refStrengthp->m_enVarrefp
                                    && refStrengthp->m_enRhsp,
                                refp, "Procedural tristate driver without projected enable");

                    AstNodeExpr* enLhsp = refStrengthp->m_enLhsp;
                    AstNodeVarRef* const enVarrefp = refStrengthp->m_enVarrefp;
                    if (VN_IS(enVarrefp, VarXRef)) {
                        AstVarRef* const localRefp
                            = new AstVarRef{enVarrefp->fileline(), newEnLhsp, VAccess::WRITE};
                        if (enLhsp == enVarrefp) {
                            enLhsp = localRefp;
                            VL_DO_DANGLING(enVarrefp->deleteTree(), enVarrefp);
                        } else {
                            enVarrefp->replaceWith(localRefp);
                            VL_DO_DANGLING(pushDeletep(enVarrefp), enVarrefp);
                        }
                    } else {
                        enVarrefp->varp(newEnLhsp);
                    }
                    UINFO(9, "       new procedural enable LHS " << enLhsp);
                    m_proceduralEnables[refStrengthp->m_assignp].push_back(
                        ProceduralEnable{enLhsp, refStrengthp->m_enRhsp});
                    refStrengthp->m_enLhsp = nullptr;
                    refStrengthp->m_enVarrefp = nullptr;
                    refStrengthp->m_enRhsp = nullptr;
                } else {
                    // Each continuous driver has private storage. Its unselected bits
                    // contribute zero, so express the complete value without a partial write.
                    AstAssignW* const assp = VN_CAST(refStrengthp->m_assignp, AssignW);
                    AstSel* const selp = assp ? VN_CAST(assp->lhsp(), Sel) : nullptr;
                    if (!retainStorage && selp && selp->fromp() == refp
                        && VN_IS(selp->lsbp(), Const) && selp->lsbConst() >= 0
                        && selp->lsbConst() <= refp->width() - selp->widthConst()
                        && !assp->timingControlp()
                        && assp->rhsp()->width() == selp->widthConst()) {
                        lsb = selp->lsbConst();
                        width = selp->widthConst();
                        AstNodeExpr* const valuep = newDeposit(selp, assp->rhsp()->unlinkFrBack());
                        refp->unlinkFrBack();
                        selp->replaceWith(refp);
                        pushDeletep(selp);
                        assp->rhsp(valuep);
                        assp->dtypeFrom(refp);
                    }
                    AstAssignW* const enLhspAssignp = new AstAssignW{
                        refp->fileline(),
                        new AstVarRef{refp->fileline(), newEnLhsp, VAccess::WRITE}, getEnp(refp)};
                    if (refStrengthp->m_delayp) {
                        enLhspAssignp->timingControlp(refStrengthp->m_delayp->cloneTree(false));
                    }
                    UINFO(9, "       newenlhspAssignp " << enLhspAssignp);
                    nodep->addStmtsp(new AstAlways{enLhspAssignp});
                }
            }

            // Append this driver to the resolution logic.
            FileLine* const fl = driver.m_refsp.front()->m_varrefp->fileline();
            AstNodeExpr* const ref1p = new AstVarRef{fl, newLhsp, VAccess::READ};
            AstNodeExpr* const ref2p = new AstVarRef{fl, newEnLhsp, VAccess::READ};
            AstNodeExpr* const andp = new AstAnd{fl, ref1p, ref2p};

            contributions.push_back(
                {andp, new AstVarRef{fl, newEnLhsp, VAccess::READ}, lsb, width});
        }

        // Assemble disjoint continuous drivers by bit range. Otherwise resolve every
        // full-width contribution in its original order, including procedural drivers.
        std::vector<const DriveContribution*> slices;
        if (contributions.size() > 1
            && std::all_of(contributions.begin(), contributions.end(),
                           [](const DriveContribution& d) { return d.m_lsb >= 0; })) {
            for (const DriveContribution& d : contributions) slices.push_back(&d);
            std::sort(slices.begin(), slices.end(),
                      [](const DriveContribution* a, const DriveContribution* b) {
                          return a->m_lsb < b->m_lsb;
                      });
            const auto overlap
                = std::adjacent_find(slices.begin(), slices.end(),
                                     [](const DriveContribution* a, const DriveContribution* b) {
                                         return a->m_lsb + a->m_width > b->m_lsb;
                                     });
            if (overlap != slices.end()) slices.clear();
        }
        AstNodeExpr* orp = nullptr;
        AstNodeExpr* enp = nullptr;
        if (!slices.empty()) {
            orp = packDriveSlices(varp->fileline(), varp->width(), slices, false);
            enp = packDriveSlices(envarp->fileline(), envarp->width(), slices, true);
        } else {
            for (const DriveContribution& d : contributions) {
                FileLine* const fl = d.m_valuep->fileline();
                orp = orp ? new AstOr{fl, orp, d.m_valuep} : d.m_valuep;
                enp = enp ? new AstOr{fl, enp, d.m_enablep} : d.m_enablep;
            }
        }
        AstAssignW* const assp = new AstAssignW{
            varp->fileline(), new AstVarRef{varp->fileline(), varp, VAccess::WRITE}, orp};
        UINFO(9, "       newassp " << assp);
        nodep->addStmtsp(new AstAlways{assp});

        AstAssignW* const enAssp = new AstAssignW{
            envarp->fileline(), new AstVarRef{envarp->fileline(), envarp, VAccess::WRITE}, enp};
        UINFO(9, "       newenassp " << enAssp);
        nodep->addStmtsp(new AstAlways{enAssp});
    }

    void insertProceduralEnableAssignments(AstNodeModule* nodep) {
        for (auto& assignEnables : m_proceduralEnables) {
            AstNodeAssign* const assignp = assignEnables.first;
            AstNodeExpr* combinedLhsp = assignp->lhsp()->unlinkFrBack();
            AstNodeExpr* combinedRhsp = assignp->rhsp()->unlinkFrBack();
            for (ProceduralEnable& enable : assignEnables.second) {
                combinedLhsp = new AstConcat{assignp->fileline(), enable.m_lhsp, combinedLhsp};
                combinedRhsp = new AstConcat{assignp->fileline(), enable.m_rhsp, combinedRhsp};
            }

            if (!VN_IS(assignp, AssignDly) && assignp->timingControlp()) {
                // A blocking intra-assignment timing control must suspend only once. Sample data
                // and enables together, then apply both after the timing control completes.
                AstVar* const sampledp
                    = new AstVar{assignp->fileline(), VVarType::MODULETEMP,
                                 "__VtriSample" + cvtToStr(m_unique++), combinedRhsp->dtypep()};
                nodep->addStmtsp(sampledp);
                assignp->lhsp(new AstVarRef{assignp->fileline(), sampledp, VAccess::WRITE});
                assignp->rhsp(combinedRhsp);
                assignp->dtypeFrom(combinedRhsp);
                AstAssign* const applyp
                    = new AstAssign{assignp->fileline(), combinedLhsp,
                                    new AstVarRef{assignp->fileline(), sampledp, VAccess::READ}};
                UINFO(9, "       new timed procedural tristate apply " << applyp);
                assignp->addNextHere(applyp);
            } else {
                // Keeping data and enables in one assignment preserves NBA scheduling and makes
                // every partial LHS update affect the identical enable footprint.
                assignp->lhsp(combinedLhsp);
                assignp->rhsp(combinedRhsp);
                assignp->dtypeFrom(combinedRhsp);
                UINFO(9, "       augmented procedural tristate assignment " << assignp);
            }
        }
        m_proceduralEnables.clear();
    }

    // isIfaceTri: true when the var is a tristate in an interface module (local or external).
    // ifaceDottedPath/ifaceModportp are non-empty only for external (cross-module) drivers;
    // empty for local drivers within the interface itself. ifaceDottedPath is the interface
    // instance path relative to nodep, recorded by V3LinkDot.
    void insertTristatesSignal(AstNodeModule* nodep, AstVar* const invarp, RefStrengthVec* refsp,
                               bool isIfaceTri, const string& ifaceDottedPath,
                               AstModport* ifaceModportp) {
        UINFO(8, "  TRISTATE EXPANDING:" << invarp);
        ++m_statTriSigs;
        m_tgraph.didProcess(invarp);
        // An interface variable has one stored value and mask per instance. Blocking and
        // nonblocking writes update both in the same assignment, including task writes.
        // A continuous driver on a sibling instance must not turn a procedural
        // initializer into a resolver that overwrites later virtual writes.
        const bool virtualInstance
            = isIfaceTri && !ifaceDottedPath.empty() && m_varAux(invarp).hasVirtualWriter;
        if (isIfaceTri && isIfaceVariable(invarp)
            && (virtualInstance || !m_varAux(invarp).nonProceduralWrite)
            && std::all_of(refsp->begin(), refsp->end(),
                           [](const RefStrength& rs) { return rs.m_procedurep; })) {
            AstVar* const maskp = getCreateEnVarp(invarp, false);
            maskp->defaultDrivenMask(true);
            for (RefStrength& rs : *refsp) {
                rs.m_enVarrefp->varp(maskp);
                rs.m_enVarrefp->name(maskp->name());
                m_proceduralEnables[rs.m_assignp].push_back({rs.m_enLhsp, rs.m_enRhsp});
                rs.m_enLhsp = nullptr;
                rs.m_enVarrefp = nullptr;
                rs.m_enRhsp = nullptr;
            }
            return;
        }
        const auto arrayIt = m_arrayElementEnables.find(invarp);
        if (arrayIt != m_arrayElementEnables.end()) arrayIt->second = readEnablep(invarp);

        // If the lhs var is a port, then we need to create ports for
        // the output (__out) and output enable (__en) signals. The
        // original port gets converted to an input. Don't tristate expand
        // if this is the top level so that we can force the final
        // tristate resolution at the top.
        // Top-level inouts are also expanded for pinsInoutEnables() or library generation.
        // Resolution is then performed by the caller or the library's SV wrapper.
        // Interface tristate vars skip port conversion (they use contribution vars instead).
        AstVar* envarp = nullptr;
        AstVar* outvarp = nullptr;  // __out
        AstVar* lhsp = invarp;  // Variable to assign drive-value to (<in> or __out)
        bool enFromParent = false;  // __en is driven by the instantiating module
        const bool isTopInout = !isIfaceTri && (invarp->direction() == VDirection::INOUT)
                                && invarp->isIO() && nodep->isTop();
        if (!isIfaceTri) {
            if (((v3Global.opt.pinsInoutEnables() || !v3Global.opt.libCreate().empty())
                 && isTopInout)
                || (!nodep->isTop() && invarp->isIO())) {
                // This var becomes an input
                invarp->varType2In();  // convert existing port to type input
                // Create an output port (__out)
                outvarp = getCreateOutVarp(invarp, isTopInout);
                outvarp->varType2Out();
                lhsp = outvarp;  // Must assign to __out, not to normal input signal
                UINFO(9, "     TRISTATE propagates up with " << lhsp);
                // Create an output enable port (__en)
                // May already be created if have foo === 1'bz somewhere
                envarp = getCreateEnVarp(invarp, isTopInout);  // dir set in visit(AstPin*)
                if (AstVar* const drivep = m_varAux(invarp).inputDriveEnp) {
                    envarp->varType2In();
                    envarp = drivep;
                } else {
                    enFromParent = !invarp->declDirection().isWritable();
                }
                outvarp->user1p(envarp);
                m_varAux(outvarp).pullp = m_varAux(invarp).pullp;  // AstPull* propagation
                m_varAux(outvarp).bitPulls
                    = m_varAux(invarp).bitPulls;  // Per-bit pull propagation
                if (m_varAux(invarp).pullp) UINFO(9, "propagate pull to " << outvarp);
                if (!m_varAux(invarp).bitPulls.empty()) {
                    UINFO(9, "propagate per-bit pulls to " << outvarp);
                }
            } else if (m_hierReads.count(invarp)) {
                envarp = getCreateEnVarp(invarp, false);
                m_hierReads.at(invarp).driveEnp = readEnablep(invarp);
            } else if (invarp->user1p()) {
                envarp = VN_AS(invarp->user1p(), Var);  // From CASEEQ, foo === 1'bz
            }
        }

        AstNodeExpr* orp = nullptr;
        AstNodeExpr* enp = nullptr;

        std::sort(refsp->begin(), refsp->end(), [](const RefStrength& a, const RefStrength& b) {
            return a.m_strength > b.m_strength;
        });

        // A collapsed net port joins one resolved network. Preserve the individual
        // drive strengths when partial resolution would erase their ordering.
        const bool exportStrengths
            = outvarp && !nodep->isTop()
              && (invarp->declDirection().isInout() || invarp->isPlainOutputNet())
              && std::any_of(refsp->begin(), refsp->end(), [](const RefStrength& ref) {
                     return ref.m_strength != VStrength::STRONG;
                 });
        const bool publicOutput
            = outvarp && isOutputVariable(invarp) && invarp->isSigUserRWPublic();
        // A blocking write must update the value seen by the next statement in the task.
        // Keep the variable storage, including disjoint continuous slice writes.
        const bool retainStorage
            = outvarp && isOutputVariable(invarp)
              && std::any_of(refsp->begin(), refsp->end(),
                             [](const RefStrength& ref) { return ref.m_procedurep; })
              && std::all_of(refsp->begin(), refsp->end(), [](const RefStrength& ref) {
                     if (ref.m_procedurep) return true;
                     const AstAssignW* const assignp = VN_CAST(ref.m_assignp, AssignW);
                     const AstSel* const selp = assignp ? VN_CAST(assignp->lhsp(), Sel) : nullptr;
                     return selp && selp->fromp() == ref.m_varrefp && VN_IS(selp->lsbp(), Const);
                 });
        if (publicOutput || retainStorage) m_outputStorageVars.insert(invarp);
        RefStrengthVec::iterator beginStrength = refsp->begin();
        while (beginStrength != refsp->end()) {
            RefStrengthVec::iterator endStrength = beginStrength + 1;
            while (endStrength != refsp->end()
                   && endStrength->m_strength == beginStrength->m_strength)
                ++endStrength;

            FileLine* const fl = beginStrength->m_varrefp->fileline();
            // For interface tristate vars, uniquify strength var names by including the
            // interface instance path, since multiple interface instances may have
            // identically-named tristate signals (e.g. io_ifc.d and io_ifc_mc.d both
            // create d__strong in the driving module)
            string strengthPrefix;
            if (isIfaceTri && !ifaceDottedPath.empty()) {
                // __DOT__ cannot appear in an encoded user name, so g.u_if and g_u_if differ
                strengthPrefix = VString::replaceSubstr(ifaceDottedPath, ".", "__DOT__") + "__";
            }
            const string strengthVarName
                = strengthPrefix + lhsp->name() + "__" + beginStrength->m_strength.ascii();

            // var__strength variable
            AstVar* const varStrengthp = new AstVar{fl, VVarType::MODULETEMP, strengthVarName,
                                                    invarp};  // 2-state ok; sep enable;
            varStrengthp->setDfgTriLowered();
            UINFO(9, "       newstrength " << varStrengthp);
            nodep->addStmtsp(varStrengthp);

            // var__strength__en variable
            AstVar* const enVarStrengthp = new AstVar{
                fl, VVarType::MODULETEMP, strengthVarName + "__en", invarp};  // 2-state ok;
            enVarStrengthp->setDfgTriLowered();
            enVarStrengthp->setTristateDriveMask();
            UINFO(9, "       newenstrength " << enVarStrengthp);
            nodep->addStmtsp(enVarStrengthp);

            aggregateTriSameStrength(nodep, varStrengthp, enVarStrengthp, beginStrength,
                                     endStrength, retainStorage);

            if (exportStrengths) {
                varStrengthp->varType2Out();
                enVarStrengthp->varType2Out();
                m_strengthPorts[invarp].push_back(
                    {varStrengthp, enVarStrengthp, beginStrength->m_strength});
            }

            AstNodeExpr* currentValuep = new AstVarRef{fl, varStrengthp, VAccess::READ};
            AstNodeExpr* currentEnablep = new AstVarRef{fl, enVarStrengthp, VAccess::READ};
            if (!outvarp && !isIfaceTri && beginStrength->m_strength < VStrength::PULL
                && (m_varAux(invarp).pullp || hasPerBitPulls(invarp))) {
                // A native pull supplies the undriven value below. Weak drivers on the
                // pulled bits cannot override it or prevent its use as that value.
                AstNot* const unpulledp = new AstNot{fl, newPullMask(invarp)};
                currentValuep = new AstAnd{fl, currentValuep, unpulledp->cloneTreePure(false)};
                currentEnablep = new AstAnd{fl, currentEnablep, unpulledp};
            }
            if (enp) {
                currentValuep
                    = new AstAnd{fl, currentValuep, new AstNot{fl, enp->cloneTreePure(false)}};
            }
            orp = orp ? new AstOr{fl, orp, currentValuep} : currentValuep;
            enp = enp ? new AstOr{fl, enp, currentEnablep} : currentEnablep;

            beginStrength = endStrength;
        }

        // A variable may be wired in one instance and written through a virtual
        // interface in another. A resolver in the shared interface would also
        // drive zero into instances that have no continuous assignment.
        if (virtualInstance) {
            FileLine* const fl = invarp->fileline();
            AstVar* const maskp = getCreateEnVarp(invarp, false);
            if (ifaceModportp) addModportVarRefIfMissing(ifaceModportp, maskp, VDirection::OUTPUT);
            const auto drive = [&](AstVar* destp, AstNodeExpr* valuep) {
                AstVarXRef* const refp
                    = newVarXRef(fl, destp, ifaceDottedPath, VAccess::WRITE, "");
                AstAssignW* const assp = new AstAssignW{fl, refp, valuep};
                assp->user2Or(U2_BOTH);
                nodep->addStmtsp(new AstAlways{assp});
            };
            drive(invarp, orp);
            drive(maskp, enp);
            return;
        }

        // For interface tristate vars, store per-module contributions for later combining.
        // The interface module owns the contribution vars; resolution happens in
        // combineIfaceContribs() after all modules are processed.
        if (isIfaceTri || (outvarp && VN_IS(nodep, Iface))) {
            // This net intentionally has multiple contributors; DFG should not emit
            // MULTIDRIVEN warnings for this lowered tristate pattern.
            invarp->setDfgAllowMultidriveTri();
            AstNodeModule* const ifaceModp = findParentModule(invarp);
            UASSERT_OBJ(ifaceModp, invarp, "Interface tristate var has no parent module");
            const int contribIdx = static_cast<int>(m_ifaceContribs[invarp].size());
            FileLine* const fl = invarp->fileline();

            // Create contribution vars in the interface module
            AstVar* const contribOutp = new AstVar{
                fl, VVarType::MODULETEMP, invarp->name() + "__out" + cvtToStr(contribIdx), invarp};
            contribOutp->setDfgTriLowered();
            UINFO(9, "       iface contribOut " << contribOutp);
            ifaceModp->addStmtsp(contribOutp);

            AstVar* const contribEnp = new AstVar{
                fl, VVarType::MODULETEMP, invarp->name() + "__en" + cvtToStr(contribIdx), invarp};
            contribEnp->setDfgTriLowered();
            UINFO(9, "       iface contribEn " << contribEnp);
            ifaceModp->addStmtsp(contribEnp);

            // If the driving module accesses the interface through a modport,
            // add the new contribution vars to the modport so VarXRefs
            // can be resolved by V3LinkDot through the modport path.
            if (ifaceModportp) {
                UINFO(9, "       adding to modport " << ifaceModportp->name());
                addModportVarRefIfMissing(ifaceModportp, contribOutp, VDirection::OUTPUT);
                addModportVarRefIfMissing(ifaceModportp, contribEnp, VDirection::OUTPUT);
            }

            // Assign drive value and enable to contribution vars.
            // External drivers use VarXRef; local drivers use VarRef.
            {
                AstNodeVarRef* const lhsp
                    = ifaceDottedPath.empty()
                          ? static_cast<AstNodeVarRef*>(
                                new AstVarRef{fl, contribOutp, VAccess::WRITE})
                          : static_cast<AstNodeVarRef*>(
                                new AstVarXRef{fl, contribOutp, ifaceDottedPath, VAccess::WRITE});
                AstAssignW* const assp = new AstAssignW{fl, lhsp, orp};
                assp->user2Or(U2_BOTH);
                nodep->addStmtsp(new AstAlways{assp});
            }
            {
                AstNodeVarRef* const lhsp
                    = ifaceDottedPath.empty()
                          ? static_cast<AstNodeVarRef*>(
                                new AstVarRef{fl, contribEnp, VAccess::WRITE})
                          : static_cast<AstNodeVarRef*>(
                                new AstVarXRef{fl, contribEnp, ifaceDottedPath, VAccess::WRITE});
                AstAssignW* const assp = new AstAssignW{fl, lhsp, enp};
                assp->user2Or(U2_BOTH);
                nodep->addStmtsp(new AstAlways{assp});
            }

            m_ifaceContribs[invarp].push_back({contribEnp, contribOutp});
            return;
        }

        // Apply pull formula: final = orp | (~enp & pull_value)
        // Always run at top level (!outvarp) so that the strength-enable expression (enp)
        // is consumed into orp even when no pull is present; pull_value is then all-zeros
        // so this is semantically a no-op but it links enp into the tree.
        // Also run at intermediate levels when there's a pull, so the pull is baked into
        // the contribution flowing up the hierarchy.
        const bool hasPull = m_varAux(lhsp).pullp || hasPerBitPulls(lhsp);
        const bool forcePull
            = hasPull && !outvarp && envarp && !enFromParent && m_forceEnVars.count(invarp);
        if (!outvarp || hasPull) {
            AstNodeExpr* undrivenp;
            if (forcePull) {
                // Use the ordinary drivers to choose the default data. The forceable sense
                // enable also includes the pull, so it cannot make that distinction.
                undrivenp = enp ? static_cast<AstNodeExpr*>(
                                      new AstNot{invarp->fileline(), enp->cloneTreePure(false)})
                                : newAllZerosOrOnes(invarp, true);
            } else if (envarp) {
                undrivenp = new AstNot{envarp->fileline(),
                                       new AstVarRef{envarp->fileline(), envarp, VAccess::READ}};
            } else if (enp) {
                undrivenp = new AstNot{enp->fileline(), enp};
                enp = nullptr;  // moved into undrivenp
            } else {
                undrivenp = newAllZerosOrOnes(invarp, true);  // LCOV_EXCL_LINE
            }

            AstConst* const pullConstp = createPerBitPullConst(lhsp);

            undrivenp = new AstAnd{invarp->fileline(), undrivenp, pullConstp};
            orp = orp ? new AstOr{invarp->fileline(), orp, undrivenp} : undrivenp;
        }

        if (enFromParent) {
            // Only pullup/pulldown drivers exist, so the local enable is unused
            VL_DO_DANGLING(enp->deleteTree(), enp);
        } else if (envarp) {
            // Ensure enp is valid (pullup/pulldown only = no active driver)
            if (!enp) enp = newAllZerosOrOnes(invarp, false);
            // Without a force, a pull drives its bits even when every active driver floats.
            if (forcePull) enp = new AstOr{invarp->fileline(), enp, newPullMask(lhsp)};
            AstAssignW* const enAssp = new AstAssignW{
                enp->fileline(), new AstVarRef{envarp->fileline(), envarp, VAccess::WRITE}, enp};
            UINFOTREE(9, enAssp, "", "enAssp");
            nodep->addStmtsp(new AstAlways{enAssp});
        }

        if (publicOutput && !retainStorage) {
            // Keep the named output variable on the path from its HDL drivers to the parent.
            // A VPI deposit on this storage must reach readers on the connected parent net.
            FileLine* const fl = invarp->fileline();
            AstAssignW* const exportp
                = new AstAssignW{fl, new AstVarRef{fl, outvarp, VAccess::WRITE},
                                 new AstVarRef{fl, invarp, VAccess::READ}};
            exportp->user2Or(U2_BOTH);
            nodep->addStmtsp(new AstAlways{exportp});
            lhsp = invarp;
        }

        // __out (child) or <in> (parent) = drive-value expression
        AstAssignW* const assp = new AstAssignW{
            lhsp->fileline(), new AstVarRef{lhsp->fileline(), lhsp, VAccess::WRITE}, orp};
        assp->user2Or(U2_BOTH);  // Don't process further; already resolved
        UINFOTREE(9, assp, "", "lhsp-eqn");
        nodep->addStmtsp(new AstAlways{assp});

        // If this is a top-level inout, make sure that the INOUT pins get __en and __out
        if ((v3Global.opt.pinsInoutEnables() || !v3Global.opt.libCreate().empty()) && isTopInout) {
            if (envarp) {
                envarp->primaryIO(true);
                envarp->direction(VDirection::OUTPUT);
                envarp->protect(invarp->protect());
            }
            if (outvarp) {
                outvarp->primaryIO(true);
                outvarp->direction(VDirection::OUTPUT);
                outvarp->protect(invarp->protect());
            }
            if (!v3Global.opt.libCreate().empty()) {
                const int id = ++m_unique;
                invarp->libInoutId(id);
                outvarp->libInoutId(id);
                envarp->libInoutId(id);
                envarp->libInoutEnable(true);
            }
        }
    }

    bool isOnlyAssignmentIsToLhsVar(const AstAssignW* const nodep) {
        if (const AstVarRef* const varRefp = VN_CAST(nodep->lhsp(), VarRef)) {
            auto foundIt = m_assigns.find(varRefp->varp());
            if (foundIt != m_assigns.end()) {
                auto const& assignsToVar = foundIt->second;
                if (assignsToVar.size() == 1 && assignsToVar[0] == nodep) return true;
            }
        }
        return false;
    }

    // Make a strength-qualified part driver a whole-net driver with floating neighbors.
    void expandStrengthSelect(AstAssignW* nodep) {
        AstSel* const selp = VN_CAST(nodep->lhsp(), Sel);
        if (!selp || !nodep->strengthSpecp()) return;
        AstVarRef* const refp = VN_CAST(selp->fromp(), VarRef);
        const AstConst* const indexp = VN_CAST(selp->lsbp(), Const);
        if (!refp || !refp->varp()->isNet() || refp->varp()->isWiredNet() || !indexp
            || indexp->num().isFourState() || indexp->width() > 32) {
            return;
        }
        const int low = indexp->toSInt();
        if (low < 0 || low > refp->width() - selp->widthConst()) return;
        const int high = refp->width() - selp->widthConst() - low;
        FileLine* const fl = nodep->fileline();
        const auto floating = [fl](int width) {
            V3Number value{fl, width, 0};
            value.setAllBitsZ();
            return new AstConst{fl, value};
        };
        AstNodeExpr* valuep = nodep->rhsp()->unlinkFrBack();
        if (low) valuep = new AstConcat{fl, valuep, floating(low)};
        if (high) valuep = new AstConcat{fl, floating(high), valuep};
        nodep->rhsp(valuep);
        selp->replaceWith(refp->unlinkFrBack());
        pushDeletep(selp);
        nodep->dtypeFrom(refp);
    }

    void lowerHighzStrength(AstAssignW* nodep) {
        AstStrengthSpec* const specp = nodep->strengthSpecp();
        if (!specp) return;
        const bool drivesOne = specp->strength0() == VStrength::HIGHZ;
        if (!drivesOne && specp->strength1() != VStrength::HIGHZ) return;
        const VStrength strength = drivesOne ? specp->strength1() : specp->strength0();
        FileLine* const fl = nodep->fileline();
        AstNodeModule* const modp = findParentModule(nodep);
        AstNodeExpr* const valuep = nodep->rhsp()->unlinkFrBack();
        // Evaluate the source once; its own floating bits remain disabled on the data input.
        AstVar* const tmpp = new AstVar{fl, VVarType::WIRE, "__VhighzData" + cvtToStr(m_unique++),
                                        valuep->dtypep()};
        modp->addStmtsp(tmpp);
        modp->addStmtsp(
            new AstAlways{new AstAssignW{fl, new AstVarRef{fl, tmpp, VAccess::WRITE}, valuep}});
        AstNodeExpr* enablep = new AstVarRef{fl, tmpp, VAccess::READ};
        if (!drivesOne) enablep = new AstNot{fl, enablep};
        nodep->rhsp(new AstBufIf1{fl, enablep, new AstVarRef{fl, tmpp, VAccess::READ}});
        specp->replaceWith(new AstStrengthSpec{fl, strength, strength});
        VL_DO_DANGLING(specp->deleteTree(), specp);
    }

    static void normalizeConditionalPull(AstAssignW* nodep) {
        AstStrengthSpec* const specp = nodep->strengthSpecp();
        if (!specp || specp->strength0() == specp->strength1()) return;
        const AstCond* const condp = VN_CAST(nodep->rhsp(), Cond);
        if (!condp) return;
        const AstConst* const thenp = VN_CAST(condp->thenp(), Const);
        const AstConst* const elsep = VN_CAST(condp->elsep(), Const);
        if (!thenp || !elsep) return;
        const AstConst* const activep = thenp->num().isAllZ() ? elsep : thenp;
        if (activep == thenp && !elsep->num().isAllZ()) return;
        // A conditional pull contributes a single polarity or floats. Only that
        // polarity participates in the existing two-state data/enable resolution.
        const bool drivesOne = activep->num().isEqAllOnes();
        if (!drivesOne && !activep->num().isEqZero()) return;
        const VStrength strength = drivesOne ? specp->strength1() : specp->strength0();
        specp->replaceWith(new AstStrengthSpec{specp->fileline(), strength, strength});
        VL_DO_DANGLING(specp->deleteTree(), specp);
    }

    void addToAssignmentList(AstAssignW* nodep) {
        normalizeConditionalPull(nodep);
        expandStrengthSelect(nodep);
        if (AstVarRef* const varRefp = VN_CAST(nodep->lhsp(), VarRef)) {
            if (varRefp->varp()->isNet()) {
                m_assigns[varRefp->varp()].push_back(nodep);
            } else if (nodep->strengthSpecp()) {
                nodep->strengthSpecp()->unlinkFrBack()->deleteTree();
            }
        } else if (AstVarRef* const varRefp = VN_CAST(nodep->lhsp()->baseFromp(true), VarRef)) {
            if (varRefp->varp()->isWiredNet()) { m_assigns[varRefp->varp()].push_back(nodep); }
        } else if (nodep->strengthSpecp()) {
            nodep->v3warn(E_UNSUPPORTED,
                          "Unsupported: Assignments with signal strength with LHS of type: "
                              << nodep->lhsp()->prettyTypeNameQ());
        }
    }

    uint8_t getStrength(const AstAssignW* const nodep, bool value) {
        if (AstStrengthSpec* const strengthSpecp = nodep->strengthSpecp()) {
            return value ? strengthSpecp->strength1() : strengthSpecp->strength0();
        }
        return VStrength::STRONG;  // default strength is strong
    }

    bool assignmentOfValueOnAllBits(const AstAssignW* const nodep, bool value) {
        if (const AstConst* const constp = VN_CAST(nodep->rhsp(), Const)) {
            const V3Number num = constp->num();
            return value ? num.isEqAllOnes() : num.isEqZero();
        }
        return false;
    }

    AstAssignW* getStrongestAssignmentOfValue(const Assigns& assigns, bool value) {
        auto maxIt = std::max_element(
            assigns.begin(), assigns.end(), [&](const AstAssignW* ap, const AstAssignW* bp) {
                const bool valuesOnRhsA = assignmentOfValueOnAllBits(ap, value);
                const bool valuesOnRhsB = assignmentOfValueOnAllBits(bp, value);
                if (!valuesOnRhsA) return valuesOnRhsB;
                if (!valuesOnRhsB) return false;
                return getStrength(ap, value) < getStrength(bp, value);
            });
        // If not all assignments have const with all bits equal to value on the RHS,
        // std::max_element will return one of them anyway, so it has to be checked before
        // returning
        return assignmentOfValueOnAllBits(*maxIt, value) ? *maxIt : nullptr;
    }

    bool isAssignmentNotStrongerThanStrength(const AstAssignW* assignp, uint8_t strength) {
        // If the value of the RHS is known and has all bits equal, only strength corresponding to
        // its value is taken into account. In opposite case, both strengths are compared.
        const uint8_t strength0 = getStrength(assignp, 0);
        const uint8_t strength1 = getStrength(assignp, 1);
        return (strength0 <= strength && strength1 <= strength)
               || (strength0 <= strength && assignmentOfValueOnAllBits(assignp, 0))
               || (strength1 <= strength && assignmentOfValueOnAllBits(assignp, 1));
    }

    AstNodeExpr* newMergeExpr(AstNodeExpr* const lhsp, AstNodeExpr* const rhsp, FileLine* const fl,
                              bool isWor) {
        AstNodeExpr* exprp = nullptr;
        if (isWor)
            exprp = new AstOr{fl, lhsp, rhsp};
        else
            exprp = new AstAnd{fl, lhsp, rhsp};
        return exprp;
    }

    void mergeWiredNetsAssignments() {
        // Support for WOR/TRIOR/WAND/TRIAND, by merging the Assignments for the
        // same Net (merge by or for WOR/TIOR and merge by and for WAND/TRIAND).
        // Only assignments with the same LHS (e.g. the same bit select) are merged.
        for (auto& varpAssigns : m_assigns) {
            Assigns& assigns = varpAssigns.second;
            if (assigns.size() <= 1) continue;
            AstVar* const varp = varpAssigns.first;
            if (!varp->isWiredNet()) continue;
            // First assignment seen for each distinct LHS, which receives the merged RHS
            std::unordered_map<VNRef<AstNodeExpr>, AstAssignW*> firstByLhs;
            Assigns firstps;
            for (AstAssignW* assignp : assigns) {
                const auto pair = firstByLhs.emplace(*assignp->lhsp(), assignp);
                if (pair.second) {
                    firstps.push_back(assignp);
                    continue;
                }
                AstAssignW* const firstp = pair.first->second;
                firstp->rhsp(newMergeExpr(firstp->rhsp()->unlinkFrBack(),
                                          assignp->rhsp()->unlinkFrBack(), firstp->fileline(),
                                          varp->isWor()));
                VL_DO_DANGLING(pushDeletep(assignp->unlinkFrBack()), assignp);
            }
            assigns = std::move(firstps);
        }
    }

    void removeNotStrongerAssignments(Assigns& assigns, const AstAssignW* strongestp,
                                      uint8_t greatestKnownStrength) {
        // Weaker assignments are these assignments that can't change the final value of the net.
        // They can be safely removed. Assignments of the same strength are also removed, because
        // duplicates aren't needed. One problem is with 2 assignments of different values and
        // equal strengths. It should result in assignment of x value, but these values aren't
        // supported now.
        auto removedIt = std::remove_if(assigns.begin(), assigns.end(), [&](AstAssignW* assignp) {
            if (assignp == strongestp) return false;
            if (isAssignmentNotStrongerThanStrength(assignp, greatestKnownStrength)) {
                // Vertices corresponding to nodes from removed assignment's subtree have to be
                // removed.
                m_tgraph.deleteVerticesFromSubtreeRecurse(assignp);
                VL_DO_DANGLING(pushDeletep(assignp->unlinkFrBack()), assignp);
                return true;
            }
            return false;
        });
        assigns.erase(removedIt, assigns.end());
    }

    void removeAssignmentsNotStrongerThanUniformConstant() {
        // If a stronger assignment of a constant with all bits equal to the same
        // value (0 or 1), is found, all weaker assignments can be safely removed.
        for (auto& varpAssigns : m_assigns) {
            Assigns& assigns = varpAssigns.second;
            if (assigns.size() <= 1) continue;
            if (varpAssigns.first->isWiredNet()) continue;
            const AstAssignW* const strongest0p = getStrongestAssignmentOfValue(assigns, 0);
            const AstAssignW* const strongest1p = getStrongestAssignmentOfValue(assigns, 1);
            const AstAssignW* strongestp = nullptr;
            uint8_t greatestKnownStrength = 0;
            const auto getIfStrongest
                = [&](const AstAssignW* const strongestCandidatep, bool value) {
                      if (!strongestCandidatep) return;
                      const uint8_t strength = getStrength(strongestCandidatep, value);
                      if (strength >= greatestKnownStrength) {
                          greatestKnownStrength = strength;
                          strongestp = strongestCandidatep;
                      }
                  };
            getIfStrongest(strongest0p, 0);
            getIfStrongest(strongest1p, 1);

            if (strongestp) {
                removeNotStrongerAssignments(assigns, strongestp, greatestKnownStrength);
            }
        }
    }

    void removeAssignmentsNotStrongerThanNonTristate() {
        // Similar function as removeAssignmentsNotStrongerThanUniformConstant, but here the
        // assignments that have strength not stronger than the strongest assignment with
        // non-tristate RHS are removed. Strengths are compared according to their smaller values,
        // because the values of RHSs are unknown. (Assignments not stronger than strongest
        // constant are already removed.)
        for (auto& varpAssigns : m_assigns) {
            Assigns& assigns = varpAssigns.second;
            if (assigns.size() <= 1) continue;
            if (varpAssigns.first->isWiredNet()) continue;
            auto maxIt = std::max_element(
                assigns.begin(), assigns.end(), [&](const AstAssignW* ap, const AstAssignW* bp) {
                    if (m_tgraph.isTristate(ap)) return !m_tgraph.isTristate(bp);
                    if (m_tgraph.isTristate(bp)) return false;
                    const uint8_t minStrengthA = std::min(getStrength(ap, 0), getStrength(ap, 1));
                    const uint8_t minStrengthB = std::min(getStrength(bp, 0), getStrength(bp, 1));
                    return minStrengthA < minStrengthB;
                });
            // If RHSs of all assignments are tristate, 1st element is returned, so it is
            // needed to check if it is non-tristate.
            const AstAssignW* const strongestp = m_tgraph.isTristate(*maxIt) ? nullptr : *maxIt;
            if (strongestp) {
                const uint8_t greatestKnownStrength
                    = std::min(getStrength(strongestp, 0), getStrength(strongestp, 1));
                removeNotStrongerAssignments(assigns, strongestp, greatestKnownStrength);
            }
        }
    }

    // VISITORS
    void visit(AstConst* nodep) override {
        UINFO(9, dbgState() << nodep);
        if (m_graphing) {
            if (!m_alhs && nodep->num().hasZ()) m_tgraph.setTristate(nodep);
        } else {
            // Detect any Z consts and convert them to 0's with an enable that is also 0.
            if (m_alhs && nodep->user1p()) {
                // A pin with 1'b0 or similar connection results in an assign with constant on LHS
                // due to the pinReconnectSimple call in visit AstPin.
                // We can ignore the output override by making a temporary
                AstVar* const varp = getCreateUnconnVarp(nodep, nodep->dtypep());
                AstNode* const newp = new AstVarRef{nodep->fileline(), varp, VAccess::WRITE};
                UINFO(9, " const->" << newp);
                nodep->replaceWith(newp);
                VL_DO_DANGLING(pushDeletep(nodep), nodep);
            } else if (m_tgraph.isTristate(nodep)) {
                m_tgraph.didProcess(nodep);
                FileLine* const fl = nodep->fileline();
                AstConst* const enp = getNonZConstp(nodep);
                V3Number num1{nodep, nodep->width()};
                num1.opAnd(nodep->num(), enp->num());  // 01X->01X, Z->0
                AstConst* const newconstp = new AstConst{fl, num1};
                nodep->replaceWith(newconstp);
                VL_DO_DANGLING(pushDeletep(nodep), nodep);
                newconstp->user1p(enp);  // Propagate up constant with non-Z bits as 1
            }
        }
    }

    void visit(AstCond* nodep) override {
        if (m_graphing) {
            iterateChildren(nodep);
            if (m_alhs) {
                associateLogic(nodep, nodep->thenp());
                associateLogic(nodep, nodep->elsep());
            } else {
                associateLogic(nodep->thenp(), nodep);
                associateLogic(nodep->elsep(), nodep);
            }
        } else {
            if (m_alhs && nodep->user1p()) {
                nodep->v3warn(E_UNSUPPORTED,
                              "Unsupported LHS tristate construct: " << nodep->prettyTypeNameQ());
                return;
            }
            iterateChildren(nodep);
            UINFO(9, dbgState() << nodep);
            // Generate the new output enable signal for this cond if either
            // expression 1 or 2 have an output enable '__en' signal. If the
            // condition has an enable, not sure what to do, so generate an
            // error.
            AstNodeExpr* const condp = nodep->condp();
            if (condp->user1p()) {
                condp->v3warn(E_UNSUPPORTED, "Unsupported: don't know how to deal with "
                                             "tristate logic in the conditional expression");
            }
            AstNodeExpr* const thenp = nodep->thenp();
            AstNodeExpr* const elsep = nodep->elsep();
            if (thenp->user1p() || elsep->user1p()) {  // else no tristates
                m_tgraph.didProcess(nodep);
                AstNodeExpr* const en1p = getEnp(thenp);
                AstNodeExpr* const en2p = getEnp(elsep);
                // The output enable of a cond is a cond of the output enable of the
                // two expressions with the same conditional.
                AstNodeExpr* const enp
                    = new AstCond{nodep->fileline(), condp->cloneTree(false), en1p, en2p};
                UINFO(9, "       newcond " << enp);
                nodep->user1p(enp);  // propagate up COND(lhsp->enable, rhsp->enable)
                if (thenp->user1p() && !thenp->user1p()->backp()) pushDeletep(thenp->user1p());
                if (elsep->user1p() && !elsep->user1p()->backp()) pushDeletep(elsep->user1p());
                thenp->user1p(nullptr);
                elsep->user1p(nullptr);
            }
        }
    }

    void visit(AstExprStmt* nodep) override {
        {
            // Not an lvalue, so on an LHS only as an index, which is read
            VL_RESTORER(m_alhs);
            m_alhs = false;
            iterateChildren(nodep);
        }
        if (m_graphing) {
            associateLogic(nodep->resultp(), nodep);
        } else if (nodep->resultp()->user1p()) {
            nodep->user1p(getEnp(nodep->resultp()));
            nodep->resultp()->user1p(nullptr);
            m_tgraph.didProcess(nodep);
        }
    }

    void visit(AstArraySel* nodep) override {
        if (m_alhs && m_assignp && m_assignp->lhsp() == nodep) {
            const auto* const refp = VN_CAST(nodep->fromp(), VarRef);
            if (refp && m_storedArrayMasks.count(refp->varp())) {
                {
                    VL_RESTORER(m_alhs);
                    m_alhs = false;
                    iterateAndNextNull(nodep->bitp());
                }
                if (!m_graphing) {
                    AstNodeExpr* const enp = nodep->user1p() ? VN_AS(nodep->user1p(), NodeExpr)
                                                             : newAllZerosOrOnes(nodep, true);
                    nodep->user1p(nullptr);
                    m_proceduralEnables[m_assignp].push_back({arrayReadEnablep(nodep), enp});
                    m_tgraph.didProcess(nodep, true);
                }
                return;
            }
        }
        iterateChildren(nodep);
        if (!m_graphing && !m_alhs && m_tgraph.isTristate(nodep)) {
            if (AstNodeExpr* const enp = arrayReadEnablep(nodep)) {
                nodep->user1p(enp);
                m_tgraph.didProcess(nodep);
                return;
            }
        }
        checkUnhandled(nodep);
    }

    void visit(AstSel* nodep) override {
        // Replacing a gate with its visited data operand revisits that operand. Its
        // mask already includes the gate control and must survive the second visit.
        if (!m_graphing && !m_alhs) {
            if (nodep->user2() & U2_NONGRAPH) return;
            nodep->user2Or(U2_NONGRAPH);
        }
        if (m_graphing) {
            iterateChildren(nodep);
            if (m_alhs) {
                associateLogic(nodep, nodep->fromp());
            } else {
                associateLogic(nodep->fromp(), nodep);
            }
        } else {
            if (m_alhs) {
                UINFO(9, dbgState() << nodep);
                if (nodep->user1p()) {
                    // Form a "deposit" instruction.  Would be nicer if we made this a new AST type
                    AstNodeExpr* const newp = newDeposit(nodep, VN_AS(nodep->user1p(), NodeExpr));
                    nodep->fromp()->user1p(newp);  // Push to varref (etc)
                    UINFOTREE(9, newp, "", "assign-sel");
                    m_tgraph.didProcess(nodep);
                }
                iterateChildren(nodep);
            } else {
                iterateChildren(nodep);
                UINFO(9, dbgState() << nodep);
                if (nodep->lsbp()->user1p()) {
                    nodep->v3warn(E_UNSUPPORTED, "Unsupported RHS tristate construct: "
                                                     << nodep->prettyTypeNameQ());
                }
                if (nodep->fromp()->user1p()) {  // SEL(VARREF, lsb)
                    AstNodeExpr* enp;
                    if (isDrivenSelect(nodep)) {
                        AstNode* const unusedp = nodep->fromp()->user1p();
                        nodep->fromp()->user1p(nullptr);
                        if (!unusedp->backp()) pushDeletep(unusedp);
                        enp = newAllZerosOrOnes(nodep, true);
                    } else {
                        enp = new AstSel{nodep->fileline(), getEnp(nodep->fromp()),
                                         nodep->lsbp()->cloneTreePure(true), nodep->widthConst()};
                    }
                    UINFO(9, "       newsel " << enp);
                    nodep->user1p(enp);  // propagate up SEL(fromp->enable, value)
                    m_tgraph.didProcess(nodep);
                }
            }
        }
    }

    void visit(AstNodeStream* nodep) override {
        if (!nodep->lhsp()->dtypep()->skipRefp()->isIntegralOrPacked()) {
            visit(static_cast<AstNode*>(nodep));
            return;
        }
        if (m_graphing) {
            iterateChildren(nodep);
            if (m_alhs) {
                associateLogic(nodep, nodep->lhsp());
            } else {
                associateLogic(nodep->lhsp(), nodep);
            }
        } else {
            if (!m_alhs) iterateChildren(nodep);
            AstNodeExpr* const sourcep = m_alhs ? nodep : nodep->lhsp();
            AstNodeExpr* const targetp = m_alhs ? nodep->lhsp() : nodep;
            if (sourcep->user1p()) {
                // Keep the data stream on the LHS for V3Const to lower after this pass.
                // Permute the enable as a whole vector instead of splitting it into bits.
                AstNodeExpr* enp = getEnp(sourcep);
                sourcep->user1p(nullptr);
                if (VN_IS(nodep, StreamL)) {
                    enp = new AstStreamL{nodep->fileline(), enp,
                                         nodep->rhsp()->cloneTreePure(false)};
                }
                targetp->user1p(enp);
                m_tgraph.didProcess(nodep);
            }
            if (m_alhs) iterateChildren(nodep);
        }
    }

    void visitExtend(AstNodeUniop* nodep, bool signExtend) {
        iterateChildren(nodep);
        if (m_graphing) {
            associateLogic(nodep->lhsp(), nodep);
        } else if (nodep->lhsp()->user1p()) {
            FileLine* const fl = nodep->fileline();
            AstNodeExpr* const enp = getEnp(nodep->lhsp());
            // Zero extension inserts driven zeros. Sign extension copies the sign bit's mask.
            if (signExtend) {
                nodep->user1p(new AstExtendS{fl, enp, nodep->width()});
            } else {
                nodep->user1p(
                    new AstNot{fl, new AstExtend{fl, new AstNot{fl, enp}, nodep->width()}});
            }
            nodep->lhsp()->user1p(nullptr);
            m_tgraph.didProcess(nodep);
        }
    }
    void visit(AstExtend* nodep) override { visitExtend(nodep, false); }
    void visit(AstExtendS* nodep) override { visitExtend(nodep, true); }
    void visit(AstReplicate* nodep) override {
        if (m_alhs) {
            visit(static_cast<AstNode*>(nodep));
            return;
        }
        iterateChildren(nodep);
        if (m_graphing) {
            associateLogic(nodep->srcp(), nodep);
        } else if (nodep->srcp()->user1p()) {
            nodep->user1p(new AstReplicate{nodep->fileline(), getEnp(nodep->srcp()),
                                           nodep->countp()->cloneTreePure(false)});
            nodep->srcp()->user1p(nullptr);
            m_tgraph.didProcess(nodep);
        }
    }
    void visit(AstConcat* nodep) override {
        if (m_graphing) {
            iterateChildren(nodep);
            if (m_alhs) {
                associateLogic(nodep, nodep->lhsp());
                associateLogic(nodep, nodep->rhsp());
            } else {
                associateLogic(nodep->lhsp(), nodep);
                associateLogic(nodep->rhsp(), nodep);
            }
        } else {
            if (m_alhs) {
                UINFO(9, dbgState() << nodep);
                if (nodep->user1p()) {
                    // Each half of the concat gets a select of the enable expression
                    AstNodeExpr* const enp = VN_AS(nodep->user1p(), NodeExpr);
                    nodep->user1p(nullptr);
                    nodep->lhsp()->user1p(new AstSel{nodep->fileline(), enp->cloneTreePure(true),
                                                     nodep->rhsp()->width(),
                                                     nodep->lhsp()->width()});
                    nodep->rhsp()->user1p(
                        new AstSel{nodep->fileline(), enp, 0, nodep->rhsp()->width()});
                    m_tgraph.didProcess(nodep);
                }
                iterateChildren(nodep);
            } else {
                iterateChildren(nodep);
                UINFO(9, dbgState() << nodep);
                // Generate the new output enable signal, just as a concat
                // identical to the data concat
                AstNodeExpr* const expr1p = nodep->lhsp();
                AstNodeExpr* const expr2p = nodep->rhsp();
                if (expr1p->user1p() || expr2p->user1p()) {  // else no tristates
                    m_tgraph.didProcess(nodep);
                    AstNodeExpr* const en1p = getEnp(expr1p);
                    AstNodeExpr* const en2p = getEnp(expr2p);
                    AstNodeExpr* const enp = new AstConcat{nodep->fileline(), en1p, en2p};
                    UINFO(9, "       newconc " << enp);
                    nodep->user1p(enp);  // propagate up CONCAT(lhsp->enable, rhsp->enable)
                    expr1p->user1p(nullptr);
                    expr2p->user1p(nullptr);
                }
            }
        }
    }

    void visit(AstArg* nodep) override {
        iterateChildren(nodep);
        AstNodeExpr* const valuep = nodep->exprp();
        if (!m_graphing && valuep && valuep->user1p()) {
            if (AstNodeFTaskRef* const callp = VN_CAST(nodep->aboveLoopp(), NodeFTaskRef)) {
                if (callp->taskp()) {
                    for (const auto& port :
                         V3Task::taskConnects(callp, callp->taskp()->declsp(), nullptr, false)) {
                        if (port.second != nodep || !port.first->isInput()
                            || !port.first->dtypep()->skipRefp()->isIntegralOrPacked()
                            || canHoldZ(port.first))
                            continue;
                        // Copy-in to a two-state input converts each undriven bit to zero.
                        AstNodeExpr* const enp = VN_AS(valuep->user1p(), NodeExpr);
                        valuep->user1p(nullptr);
                        nodep->exprp(new AstAnd{nodep->fileline(), valuep->unlinkFrBack(), enp});
                        break;
                    }
                }
            }
        }
        checkUnhandled(nodep);
    }

    void visit(AstNodeConsItem* nodep) override {
        iterateChildren(nodep);
        // Unpacked aggregates have no enables, so Z bits of an item read as 0,
        // as they do for a Z assigned to a non-tristate variable
        if (m_graphing) return;
        if (AstNode* const enp = nodep->valuep()->user1p()) {
            nodep->valuep()->user1p(nullptr);
            VL_DO_DANGLING(pushDeletep(enp), enp);
        }
    }

    void visit(AstBufIf1* nodep) override {
        // For BufIf1, the enable is the LHS expression
        iterateChildren(nodep);
        UINFO(9, dbgState() << nodep);
        if (m_graphing) {
            associateLogic(nodep->rhsp(), nodep);
            m_tgraph.setTristate(nodep);
        } else {
            UINFOTREE(9, nodep->backp(), "", "bufif");
            if (m_alhs) {
                nodep->v3warn(E_UNSUPPORTED,
                              "Unsupported LHS tristate construct: " << nodep->prettyTypeNameQ());
                return;
            }
            m_tgraph.didProcess(nodep);
            AstNodeExpr* const expr1p = nodep->lhsp()->unlinkFrBack();
            AstNodeExpr* const expr2p = nodep->rhsp()->unlinkFrBack();
            AstNodeExpr* enp;
            if (AstNodeExpr* const en2p = VN_AS(expr2p->user1p(), NodeExpr)) {
                enp = new AstAnd{nodep->fileline(), expr1p, en2p};
            } else {
                enp = expr1p;
            }
            expr1p->user1p(nullptr);
            expr2p->user1p(enp);  // Becomes new node
            // Don't need the BufIf any more, can just have the data direct
            nodep->replaceWith(expr2p);
            UINFO(9, "   bufif  datap=" << expr2p);
            UINFO(9, "   bufif  enp=" << enp);
            VL_DO_DANGLING(pushDeletep(nodep), nodep);
        }
    }

    // The result of a bitwise or logical AND/OR is driven even if an input is Z
    // (IEEE 1800-2023 11.4.7 and 11.4.8).
    void visitAndOr(AstNodeBiop* nodep) {
        iterateChildren(nodep);
        if (!m_graphing) {
            for (AstNodeExpr* const exprp : {nodep->lhsp(), nodep->rhsp()}) {
                if (exprp->user1p() && !exprp->user1p()->backp()) pushDeletep(exprp->user1p());
                exprp->user1p(nullptr);
            }
            m_tgraph.didProcess(nodep, true);
        }
    }
    void visit(AstAnd* nodep) override { visitAndOr(nodep); }
    void visit(AstOr* nodep) override { visitAndOr(nodep); }
    void visit(AstLogAnd* nodep) override { visitAndOr(nodep); }
    void visit(AstLogOr* nodep) override { visitAndOr(nodep); }

    void visitAssign(AstNodeAssign* nodep) {
        VL_RESTORER(m_alhs);
        VL_RESTORER(m_assignp);
        VL_RESTORER(m_currentStrength);
        VL_RESTORER(m_currentDelayp);
        m_assignp = nodep;
        if (VN_IS(nodep->rhsp(), CReset)) return;
        if (AstAssignW* const assignWp = VN_CAST(nodep, AssignW)) {
            m_currentDelayp = VN_CAST(assignWp->timingControlp(), Delay);
        }
        if (m_graphing) {
            if (AstAssignW* assignWp = VN_CAST(nodep, AssignW)) {
                if (assignWp->getLhsNetDelay()) return;
                if (assignWp->timingControlp() && !m_currentDelayp) return;
                // Separate data and enable assignments cannot preserve distinct rise/fall delays.
                if (m_currentDelayp && m_currentDelayp->fallDelay()) return;
                if (!assignWp->timingControlp()) addToAssignmentList(assignWp);
            }

            const bool wireAssign = VN_IS(nodep, AssignW);
            const bool storedAssign = VN_IS(nodep, Assign) || VN_IS(nodep, AssignDly);
            if ((wireAssign || storedAssign) && nodep->lhsp()->exists([&](const AstVarRef* refp) {
                    const AstVar* const destp = refp->varp();
                    if (!refp->access().isWriteOrRW()) return false;
                    if (storedAssign)
                        return isOutputVariable(destp)
                               && (!m_valueOnlyOutputs.count(destp)
                                   || m_storedArrayMasks.count(refp->varp()));
                    // A read from another scope must see the driven bits of a variable
                    // that is continuously assigned a value containing Z.
                    return destp->isNetOrImplicitInout() || destp->isPlainOutputNet()
                           || ((m_hierReads.count(refp->varp())
                                || m_arrayElementEnables.count(refp->varp()))
                               && !m_provenDriven.count(destp));
                })) {
                // A captured input updates the output variable's value and mask together.
                forEachDriveOperand(nodep->rhsp(), [&](AstNodeExpr* operandp) {
                    if (AstArraySel* const selp = VN_CAST(operandp, ArraySel)) {
                        const AstNodeVarRef* const refp = arrayBasep(selp);
                        if (refp
                            && (m_resolvedArrays.count(refp->varp())
                                || m_storedArrayMasks.count(refp->varp())))
                            m_tgraph.setTristate(selp);
                    }
                    if (AstVarRef* const refp = VN_CAST(operandp, VarRef)) {
                        AstVar* const varp = refp->varp();
                        // Whole unpacked arrays have no single packed enable mask.
                        if (varp->dtypep()->skipRefp()->isIntegralOrPacked() && canHoldZ(varp)
                            && (varp->isNet() || varp->isIO()
                                || varp->varType() == VVarType::VAR)) {
                            // Inout reads already carry the full resolved parent enable.
                            if (!varp->declDirection().isInout()) m_tgraph.forwardRead(refp);
                            // Only module ports can import a parent drive enable. A subroutine
                            // formal also has input direction, but has no corresponding port mask.
                            if (varp->isInput() && !varp->isFuncLocal() && !m_modp->isTop()
                                && !m_provenDriven.count(varp)
                                && !m_unusedInputReads.count(refp)) {
                                m_tgraph.setTristate(refp);
                            }
                        }
                    }
                });
            }
            if (nodep->user2() & U2_GRAPHING) return;
            VL_RESTORER(m_logicp);
            m_logicp = nodep;
            nodep->user2Or(U2_GRAPHING);
            iterateAndNextNull(nodep->rhsp());
            m_alhs = true;
            iterateAndNextNull(nodep->lhsp());
            m_alhs = false;
            associateLogic(nodep->rhsp(), nodep);
            associateLogic(nodep, nodep->lhsp());
        } else {
            if (nodep->user2() & U2_NONGRAPH) {
                return;  // Iterated here, or created assignment to ignore
            }
            nodep->user2Or(U2_NONGRAPH);
            if (const auto* const refp = VN_CAST(nodep->lhsp(), VarRef)) {
                const auto it = m_storedArrayMasks.find(refp->varp());
                if (it != m_storedArrayMasks.end()) {
                    nodep->addNextHere(nodep->cloneType(
                        new AstVarRef{refp->fileline(), it->second, VAccess::WRITE},
                        newArrayMask(it->second->dtypep(), true)));
                }
            }
            iterateAndNextNull(nodep->rhsp());
            UINFO(9, dbgState() << nodep);
            UINFOTREE(9, nodep, "", "assign");
            if (m_procedurep) {
                UASSERT_OBJ(!VN_IS(nodep, AssignW), nodep,
                            "Continuous assignment inside procedural process");
                AstNodeExpr* const enp
                    = nodep->rhsp()->user1p()
                          ? VN_AS(nodep->rhsp()->user1p(), NodeExpr)->cloneTreePure(false)
                          : newAllZerosOrOnes(nodep->lhsp(), true);
                const bool inserted = m_assignEnps.emplace(nodep, enp).second;
                UASSERT_OBJ(inserted, nodep, "Procedural assignment enable recorded twice");
            }
            // if the rhsp of this assign statement has an output enable driver,
            // then propagate the corresponding output enable assign statement.
            // down the lvalue tree by recursion for eventual attachment to
            // the appropriate output signal's VarRef.
            if (nodep->rhsp()->user1p()) {
                nodep->lhsp()->user1p(nodep->rhsp()->user1p());
                nodep->rhsp()->user1p(nullptr);
                UINFO(9, "   enp<-rhs " << nodep->lhsp()->user1p());
                m_tgraph.didProcess(nodep);
            } else {
                // Non-tristate RHS. For SEL assigns to tristate variables, we still
                // need to track which bits are driven by creating a proper enable.
                if (AstSel* const selp = VN_CAST(nodep->lhsp(), Sel)) {
                    if (AstNodeVarRef* const varrefp = VN_CAST(selp->fromp(), NodeVarRef)) {
                        if (m_tgraph.isTristate(varrefp->varp())) {
                            // Create an all-1s enable for the SEL width - this will be
                            // deposited into the correct bit positions by newDeposit
                            nodep->lhsp()->user1p(newAllZerosOrOnes(nodep->lhsp(), true));
                            UINFO(9, "   enp<-nonTri SEL " << nodep->lhsp()->user1p());
                            m_tgraph.didProcess(nodep);
                        } else {
                            m_tgraph.didProcess(nodep, true);
                        }
                    } else {
                        m_tgraph.didProcess(nodep, true);  // LCOV_EXCL_LINE
                    }
                } else {
                    // Don't set user1p here as there are no handlers for many LHS node types
                    // (ArraySel, MemberRef, StructSel, etc.) and checkUnhandled() would error.
                    m_tgraph.didProcess(nodep, true);
                }
            }
            m_alhs = true;  // And user1p() will indicate tristate equation, if any
            if (AstAssignW* const assignWp = VN_CAST(nodep, AssignW)) {
                if (AstStrengthSpec* const specp = assignWp->strengthSpecp()) {
                    if (specp->strength0() != specp->strength1()) {
                        // Unequal strengths are not a problem if the assignment is the only
                        // assignment to its variable. Unfortunately, m_assigns map stores only
                        // assignments to var. Selects are not inserted, so they may be handled
                        // improperly
                        if (!isOnlyAssignmentIsToLhsVar(assignWp)) {
                            assignWp->v3warn(
                                E_UNSUPPORTED,
                                "Unsupported: Unable to resolve unequal strength specifier");
                        }
                    } else {
                        m_currentStrength = specp->strength0();
                    }
                }
            }
            iterateAndNextNull(nodep->lhsp());
        }
    }
    void visit(AstAssignW* nodep) override { visitAssign(nodep); }
    void visitProceduralAssign(AstNodeAssign* nodep) {
        if (m_graphing) {
            // Each branch has its own first-write classification. A two-state
            // predicate selects just one branch, including when both branches
            // acquire the same two-state representation later.
            if (AstCond* const muxp = VN_CAST(nodep->rhsp(), Cond)) {
                const AstNodeDType* const typep = muxp->condp()->dtypep()->skipRefp();
                if (VN_IS(nodep->lhsp(), VarRef) && !nodep->timingControlp()
                    && !typep->isFourstate() && !typep->mimicsFourstate()
                    && muxp->exists([](const AstConst* p) { return p->num().isFourState(); })) {
                    AstNodeExpr* const destp = nodep->lhsp()->unlinkFrBack();
                    AstNodeExpr* const otherp = destp->cloneTree(false);
                    AstIf* const branchp
                        = new AstIf{nodep->fileline(), muxp->condp()->unlinkFrBack(),
                                    nodep->cloneType(destp, muxp->thenp()->unlinkFrBack()),
                                    nodep->cloneType(otherp, muxp->elsep()->unlinkFrBack())};
                    nodep->replaceWith(branchp);
                    pushDeletep(nodep);
                    iterate(branchp);
                    return;
                }
            }
            using Literal = AstNodeAssign::WriteLiteral;
            const AstConst* const cp = VN_CAST(nodep->rhsp(), Const);
            if (cp && cp->num().isAllX()) {
                nodep->writeLiteral(Literal::ALL_X);
            } else if (nodep->rhsp()->exists(
                           [](const AstConst* p) { return p->num().isFourState(); })) {
                nodep->writeLiteral(Literal::WITH_XZ);
            }
        }
        visitAssign(nodep);
    }
    void visit(AstAssign* nodep) override { visitProceduralAssign(nodep); }
    void visit(AstAssignDly* nodep) override { visitProceduralAssign(nodep); }
    void visit(AstAssignCont* nodep) override {
        // A hierarchical driver cannot take ownership of the target's procedural storage here.
        if (nodep->lhsp()->exists([](const AstVarXRef*) { return true; })) {
            visit(static_cast<AstNode*>(nodep));
        } else {
            visitAssign(nodep);
        }
    }
    // Deassign changes the mode of the procedural driver without contributing a new value.
    void visit(AstDeassign*) override {}

    void visit(AstSenItem* nodep) override {
        iterateChildren(nodep);
        AstNodeExpr* const valuep = nodep->sensp();
        if (!m_graphing && nodep->edgeType() == VEdgeType::ET_CHANGED && valuep
            && valuep->dtypep()->skipRefp()->isIntegralOrPacked() && valuep->isPure()) {
            if (AstNodeExpr* const enp = comparisonDriverEnablep(valuep, DriveUse::EVENT)) {
                // A resolved zero and high impedance have the same two-state data bits.
                // Include the resolved drive mask when observing a value change.
                nodep->sensp(new AstConcat{nodep->fileline(), enp, valuep->unlinkFrBack()});
                return;
            }
        }
        checkUnhandled(nodep);
    }
    void visit(AstNodeProcedure* nodep) override {
        VL_RESTORER(m_procedurep);
        const AstAlways* const alwaysp = VN_CAST(nodep, Always);
        m_procedurep = alwaysp && alwaysp->keyword() == VAlwaysKwd::CONT_ASSIGN ? nullptr : nodep;
        iterateChildren(nodep);
        checkUnhandled(nodep);
    }
    void visit(AstAlias* nodep) override {
        VL_RESTORER(m_alhs);
        VL_RESTORER(m_inAlias);
        m_inAlias = true;
        if (m_graphing) {
            if (nodep->user2() & U2_GRAPHING) return;
            m_alhs = true;  // In AstAlias all operands should be considered as lhs
            iterateChildren(nodep);
            for (AstNode* const itemp : nodep->itemspList()) {
                associateLogic(itemp, nodep);
                associateLogic(nodep, itemp);
            }
        } else {
            iterateChildren(nodep);
        }
    }

    template <typename T_Func>
    static void forEachCaseComparedNet(AstNodeBiop* nodep, const T_Func& func) {
        const AstConst* const constp = VN_CAST(nodep->lhsp(), Const);
        if (!constp || !constp->num().hasZ()) return;
        forEachDriveOperand(nodep->rhsp(), [&](AstNodeExpr* operandp) {
            const AstNodeVarRef* const refp = VN_CAST(operandp, NodeVarRef);
            if (refp && refp->varp()->isNet() && !refp->varp()->isIO()) func(refp->varp());
        });
    }
    AstNodeExpr* takeCaseEnablep(AstNodeExpr* exprp) {
        if (AstNodeExpr* const enp = VN_AS(exprp->user1p(), NodeExpr)) {
            exprp->user1p(nullptr);
            return enp;
        }
        return getEnExprBasedOnOriginalp(exprp);
    }
    void visitCaseOperand(AstNodeExpr* exprp) {
        if (AstConcat* const concatp = VN_CAST(exprp, Concat)) {
            visitCaseOperand(concatp->lhsp());
            visitCaseOperand(concatp->rhsp());
            // Case equality observes every bit.  A Z literal supplies its mask during
            // traversal, while an adjacent ordinary net may still need its resolved mask.
            AstNodeExpr* const lhsEnp = takeCaseEnablep(concatp->lhsp());
            AstNodeExpr* const rhsEnp = takeCaseEnablep(concatp->rhsp());
            if (lhsEnp && rhsEnp) {
                concatp->user1p(new AstConcat{concatp->fileline(), lhsEnp, rhsEnp});
            } else {
                if (lhsEnp) VL_DO_DANGLING(lhsEnp->deleteTree(), lhsEnp);
                if (rhsEnp) VL_DO_DANGLING(rhsEnp->deleteTree(), rhsEnp);
            }
            m_tgraph.didProcess(concatp, true);
        } else {
            iterate(exprp);
        }
    }
    void visitCaseEq(AstNodeBiop* nodep, bool neq) {
        if (m_graphing) {
            iterateChildren(nodep);
            // Resolve even ordinary drivers to distinguish driven bits from floating bits.
            forEachCaseComparedNet(nodep, [&](AstVar* varp) {
                if (findParentModule(varp) == m_modp && !m_aliasMasks.count(varp)) {
                    m_tgraph.setTristate(varp);
                }
            });
        } else {
            checkUnhandled(nodep);
            // Unsupported: A === 3'b000 should compare with the enables, but we don't do
            // so at present, we only compare if there is a z in the equation.
            // Otherwise we'd need to attach an enable to every signal, then optimize them
            // away later when we determine the signal has no tristate
            iterate(nodep->lhsp());
            const AstConst* const comparedp = VN_CAST(nodep->lhsp(), Const);
            AstNodeStmt* saveIndexp = nullptr;
            if (comparedp && comparedp->user1p()) {
                // Both the data and drive mask need the same evaluated indices.
                AstNodeExpr* const exprp = nodep->rhsp();
                AstNodeVarRef* const basep = arrayBasep(exprp);
                if (basep && m_resolvedArrays.count(basep->varp()) && VN_IS(exprp, ArraySel)) {
                    for (AstNodeExpr* fromp = basep; fromp != exprp;) {
                        AstArraySel* const selp = VN_AS(fromp->backp(), ArraySel);
                        if (!selp->bitp()->isPure()) {
                            AstVar* indexp = nullptr;
                            AstAssign* const assignp = saveConditionValue(
                                selp->bitp()->unlinkFrBack(), nullptr, indexp);
                            selp->bitp(new AstVarRef{selp->fileline(), indexp, VAccess::READ});
                            saveIndexp = AstNode::addNext(saveIndexp, assignp);
                        }
                        fromp = selp;
                    }
                }
                visitCaseOperand(nodep->rhsp());
            } else {
                iterate(nodep->rhsp());
            }
            UINFO(9, dbgState() << nodep);
            // Constification always moves const to LHS
            AstConst* const constp = VN_CAST(nodep->lhsp(), Const);
            if (constp && constp->user1p()) {
                // 3'b1z0 -> ((3'b101 == in__en) && (3'b100 == (in & 3'b101)))
                AstNodeExpr* const rhsp = nodep->rhsp();
                rhsp->unlinkFrBack();
                FileLine* const fl = nodep->fileline();
                AstNodeExpr* const enRhsp = takeCaseEnablep(rhsp);
                if (!enRhsp) {
                    nodep->rhsp(rhsp);
                    return;
                }
                // A floating bit has no data value. Its two-state payload may still
                // contain a value from a previous driver.
                AstConst* const enablesp = VN_AS(constp->user1p(), Const);
                const V3Number& mask = enablesp->num();
                const int width = mask.countOnes();
                const int end = mask.mostSetBitP1();
                AstNodeExpr* dataEqp;
                if (width && end - width + 1 == static_cast<int>(mask.leastSetBitP1())) {
                    // A contiguous range needs only the observed payload bits.
                    V3Number expected{nodep, width};
                    expected.opSel(constp->num(), end - 1, end - width);
                    dataEqp = new AstEqCase{fl, new AstConst{fl, expected},
                                            new AstSel{fl, rhsp, end - width, width}};
                } else {
                    dataEqp = new AstEqCase{fl, new AstConst{fl, constp->num()},
                                            new AstAnd{fl, rhsp, enablesp->cloneTreePure(false)}};
                }
                // Evaluate the data operand even when its enable cannot match.
                AstNodeExpr* newp = new AstLogAnd{fl, dataEqp, new AstEq{fl, enablesp, enRhsp}};
                constp->user1p(nullptr);
                if (neq) newp = new AstLogNot{fl, newp};
                if (saveIndexp) newp = new AstExprStmt{fl, saveIndexp, newp};
                UINFO(9, "       newceq " << newp);
                UINFOTREE(9, nodep, "", "caseeq-old");
                UINFOTREE(9, newp, "", "caseeq-new");
                nodep->replaceWith(newp);
                VL_DO_DANGLING(pushDeletep(nodep), nodep);
            } else if (constp && nodep->rhsp()->user1p()) {
                FileLine* const fl = nodep->fileline();
                constp->unlinkFrBack();
                AstNodeExpr* const rhsp = nodep->rhsp()->unlinkFrBack();
                AstNodeExpr* newp = new AstLogAnd{fl, new AstEqCase{fl, constp, rhsp},
                                                  new AstEq{fl, newAllZerosOrOnes(constp, false),
                                                            VN_AS(rhsp->user1p(), NodeExpr)}};
                if (neq) newp = new AstLogNot{fl, newp};
                rhsp->user1p(nullptr);
                UINFO(9, "       newceq " << newp);
                UINFOTREE(9, nodep, "", "caseeq-old");
                UINFOTREE(9, newp, "", "caseeq-new");
                nodep->replaceWith(newp);
                VL_DO_DANGLING(pushDeletep(nodep), nodep);
            } else {
                checkUnhandled(nodep);
            }
        }
    }
    void visitEqNeqWild(AstNodeBiop* nodep) {
        if (!VN_IS(nodep->rhsp(), Const) && nodep->rhsp()->dtypep()->isFourstate()) {
            nodep->v3warn(E_UNSUPPORTED,
                          "Unsupported: RHS of ==? or !=? is fourstate but not a constant");
            // rhs we want to keep X/Z intact, so otherwise ignore
        }
        iterateAndNextNull(nodep->lhsp());
        if (nodep->lhsp()->user1p()) {
            nodep->v3warn(E_UNSUPPORTED,
                          "Unsupported LHS tristate construct: " << nodep->prettyTypeNameQ());
            return;
        }
    }
    static bool canHoldZ(const AstNode* nodep) {
        const AstNodeDType* const dtypep = nodep->dtypep()->skipRefp();
        return dtypep->isFourstate() || dtypep->mimicsFourstate();
    }
    AstNodeExpr* comparisonNetEnablep(AstVar* varp) {
        if (!m_tgraph.isTristate(varp)) return nullptr;
        return readEnableWithPulls(
            varp, new AstVarRef{varp->fileline(), localReadEnablep(varp), VAccess::READ});
    }
    enum class DriveUse : uint8_t { COMPARISON, SNAPSHOT, EVENT, VIRTUAL_WRITE };

    // Return the per-bit drive mask of a reference or a wiring expression.
    // A null result leaves the expression's existing two-state lowering in place.
    AstNodeExpr* comparisonDriverEnablep(AstNodeExpr* exprp, DriveUse use = DriveUse::COMPARISON) {
        if (!exprp) return nullptr;
        FileLine* const fl = exprp->fileline();
        // Virtual writes are collected before the module graphs exist. Only explicit
        // floating bits in the expression are available here.
        if (use == DriveUse::VIRTUAL_WRITE) {
            if (auto* const cp = VN_CAST(exprp, Const)) {
                return cp->num().hasZ() ? getNonZConstp(cp) : nullptr;
            }
            if (VN_IS(exprp, NodeVarRef)) return nullptr;
        }
        if (use == DriveUse::SNAPSHOT) {
            if (VN_IS(exprp, CReset) || V3Tristate::isDrivenResult(exprp))
                return newAllZerosOrOnes(exprp, true);
            if (VN_IS(exprp, Const) || VN_IS(exprp, NodeVarRef)) {
                return getEnExprBasedOnOriginalp(exprp);
            }
        }
        if (use == DriveUse::EVENT && canHoldZ(exprp)) {
            if (AstArraySel* const selp = VN_CAST(exprp, ArraySel)) return arrayReadEnablep(selp);
            if (AstVarXRef* const refp = VN_CAST(exprp, VarXRef)) {
                return m_hierReads.count(refp->varp()) ? hierReadEnablep(refp) : nullptr;
            }
        }
        if (AstVarRef* const refp = VN_CAST(exprp, VarRef)) {
            if (canHoldZ(refp->varp())) return comparisonNetEnablep(refp->varp());
        } else if (AstSel* const selp = VN_CAST(exprp, Sel)) {
            if (!selp->lsbp()->isPure()) return nullptr;
            if (AstNodeExpr* const enp = comparisonDriverEnablep(selp->fromp(), use)) {
                return new AstSel{fl, enp, selp->lsbp()->cloneTree(false), selp->widthConst()};
            }
        } else if (VN_IS(exprp, Extend) || VN_IS(exprp, ExtendS)) {
            if (AstNodeExpr* const enp
                = comparisonDriverEnablep(VN_AS(exprp, NodeUniop)->lhsp(), use)) {
                if (VN_IS(exprp, ExtendS)) return new AstExtendS{fl, enp, exprp->width()};
                // Zero extension inserts known bits regardless of the source enable.
                return new AstNot{fl, new AstExtend{fl, new AstNot{fl, enp}, exprp->width()}};
            }
        } else if (AstConcat* const concatp = VN_CAST(exprp, Concat)) {
            AstNodeExpr* const lhsEnp = comparisonDriverEnablep(concatp->lhsp(), use);
            AstNodeExpr* const rhsEnp = comparisonDriverEnablep(concatp->rhsp(), use);
            if (lhsEnp || rhsEnp) {
                return new AstConcat{fl,
                                     lhsEnp ? lhsEnp : newAllZerosOrOnes(concatp->lhsp(), true),
                                     rhsEnp ? rhsEnp : newAllZerosOrOnes(concatp->rhsp(), true)};
            }
        } else if (AstReplicate* const repp = VN_CAST(exprp, Replicate)) {
            if (AstNodeExpr* const enp = comparisonDriverEnablep(repp->srcp(), use)) {
                return new AstReplicate{fl, enp, repp->countp()->cloneTreePure(false)};
            }
        } else if (AstCond* const condp = VN_CAST(exprp, Cond)) {
            if (!condp->condp()->isPure()) return nullptr;
            AstNodeExpr* const thenp = comparisonDriverEnablep(condp->thenp(), use);
            AstNodeExpr* const elsep = comparisonDriverEnablep(condp->elsep(), use);
            if (thenp || elsep) {
                return new AstCond{fl, condp->condp()->cloneTree(false),
                                   thenp ? thenp : newAllZerosOrOnes(condp->thenp(), true),
                                   elsep ? elsep : newAllZerosOrOnes(condp->elsep(), true)};
            }
        }
        return nullptr;
    }
    AstNodeExpr* conditionOperandEnablep(AstNodeExpr* exprp) {
        AstVarRef* const refp = VN_CAST(exprp, VarRef);
        if (!refp) return comparisonDriverEnablep(exprp);
        if (!canHoldZ(refp->varp())) return nullptr;
        AstVar* const varp = refp->varp();
        if (AstNodeExpr* const enp = comparisonNetEnablep(varp)) return enp;
        if (!varp->isNet() || m_varAux(varp).pullp || hasPerBitPulls(varp)) return nullptr;
        const auto it = m_assigns.find(varp);
        if (it == m_assigns.end() || it->second.size() != 1) return nullptr;
        return comparisonDriverEnablep(it->second.front()->rhsp());
    }
    AstNodeExpr* comparisonKnownp(AstNodeExpr* nodep) {
        if (AstNodeBiop* const bip = VN_CAST(nodep, NodeBiop)) {
            if (!(VN_IS(bip, Eq) || VN_IS(bip, Neq)) || bip->lhsp()->width() != 1
                || bip->rhsp()->width() != 1)
                return nullptr;
            AstNodeExpr* const leftp = conditionOperandEnablep(bip->lhsp());
            AstNodeExpr* const rightp = conditionOperandEnablep(bip->rhsp());
            if (leftp && rightp) return new AstAnd{nodep->fileline(), leftp, rightp};
            return leftp ? leftp : rightp;
        }
        return conditionOperandEnablep(nodep);
    }
    // The two bits mean definitely true and possibly true. False = 00, X/Z = 01,
    // true = 11. Bitwise AND/OR on these pairs give the scalar truth tables.
    static AstConst* truthConstant(AstNode* nodep, uint32_t value) {
        return new AstConst{nodep->fileline(), V3Number{nodep, 2, value}};
    }
    bool encodeVectorComparison(AstNodeBiop* nodep, bool negate) {
        if (!(VN_IS(nodep, Eq) || VN_IS(nodep, Neq)) || nodep->lhsp()->width() <= 1
            || nodep->lhsp()->width() != nodep->rhsp()->width()
            || !nodep->lhsp()->dtypep()->skipRefp()->isIntegralOrPacked()) {
            return false;
        }
        AstNodeExpr* const leftp = conditionOperandEnablep(nodep->lhsp());
        AstNodeExpr* const rightp = conditionOperandEnablep(nodep->rhsp());
        if (!leftp && !rightp) return false;
        FileLine* const fl = nodep->fileline();
        AstNodeExpr* const maskp
            = leftp && rightp ? new AstAnd{fl, leftp, rightp} : (leftp ? leftp : rightp);
        // A differing jointly driven bit decides equality even if another bit is Z.
        // Otherwise all bits must be driven to distinguish equality from unknown.
        AstNodeExpr* const knownp = new AstRedAnd{fl, maskp->cloneTreePure(false)};
        AstNodeExpr* const diffp
            = new AstXor{fl, nodep->lhsp()->unlinkFrBack(), nodep->rhsp()->unlinkFrBack()};
        AstNodeExpr* const mismatchp = new AstRedOr{fl, new AstAnd{fl, maskp, diffp}};
        const bool match = VN_IS(nodep, Eq) != negate;
        AstNodeExpr* const resultp = new AstCond{
            fl, mismatchp, truthConstant(nodep, match ? 0 : 3),
            new AstCond{fl, knownp, truthConstant(nodep, match ? 3 : 0), truthConstant(nodep, 1)}};
        nodep->replaceWith(resultp);
        VL_DO_DANGLING(pushDeletep(nodep), nodep);
        return true;
    }
    static AstNodeExpr* encodeKnownBoolean(AstNodeExpr* valuep, bool negate) {
        return new AstCond{valuep->fileline(), valuep, truthConstant(valuep, negate ? 0 : 3),
                           truthConstant(valuep, negate ? 3 : 0)};
    }
    AstAssign* saveConditionValue(AstNodeExpr* valuep, AstNodeFTask* ftaskp, AstVar*& tmpp) {
        FileLine* const fl = valuep->fileline();
        tmpp = new AstVar{fl, VVarType::MODULETEMP, "__VtriCond" + cvtToStr(m_unique++),
                          valuep->dtypep()};
        if (ftaskp) {
            tmpp->funcLocal(true);
            ftaskp->prependDeclsp(tmpp);
        } else {
            m_modp->addStmtsp(tmpp);
        }
        return new AstAssign{fl, new AstVarRef{fl, tmpp, VAccess::WRITE}, valuep};
    }
    // Replace a supported scalar expression with its two-bit truth value only when it
    // depends on a tristate operand. Negation applies De Morgan's law through groups.
    bool encodeCondition(AstNodeExpr* nodep, AstNodeFTask* ftaskp, bool negate = false) {
        if (nodep->width() != 1) return false;
        FileLine* const fl = nodep->fileline();
        if (VN_IS(nodep, Not) || VN_IS(nodep, LogNot)) {
            AstNodeUniop* const unp = VN_AS(nodep, NodeUniop);
            if (!encodeCondition(unp->lhsp(), ftaskp, !negate)) return false;
            unp->replaceWith(unp->lhsp()->unlinkFrBack());
            VL_DO_DANGLING(unp->deleteTree(), unp);
            return true;
        }
        if (VN_IS(nodep, LogAnd) || VN_IS(nodep, LogOr) || VN_IS(nodep, And) || VN_IS(nodep, Or)) {
            AstNodeBiop* const bip = VN_AS(nodep, NodeBiop);
            const bool encodedLeft = encodeCondition(bip->lhsp(), ftaskp, negate);
            const bool encodedRight = encodeCondition(bip->rhsp(), ftaskp, negate);
            if (!encodedLeft && !encodedRight) return false;
            const bool conjunction = (VN_IS(bip, LogAnd) || VN_IS(bip, And)) != negate;
            const bool shortCircuit = VN_IS(bip, LogAnd) || VN_IS(bip, LogOr);
            AstNodeExpr* leftp = bip->lhsp()->unlinkFrBack();
            AstNodeExpr* rightp = bip->rhsp()->unlinkFrBack();
            if (!encodedLeft) leftp = encodeKnownBoolean(leftp, negate);
            if (!encodedRight) rightp = encodeKnownBoolean(rightp, negate);

            AstVar* tmpp = nullptr;
            AstAssign* savep = nullptr;
            if (shortCircuit) {
                // The left operand determines whether rhs runs and participates in the
                // result. Sample it once before any side effects on the right (IEEE 11.3.5).
                savep = saveConditionValue(leftp, ftaskp, tmpp);
                leftp = new AstVarRef{fl, tmpp, VAccess::READ};
            }
            AstNodeExpr* resultp = conjunction
                                       ? static_cast<AstNodeExpr*>(new AstAnd{fl, leftp, rightp})
                                       : static_cast<AstNodeExpr*>(new AstOr{fl, leftp, rightp});
            if (shortCircuit) {
                const uint32_t decisive = conjunction ? 0 : 3;
                resultp = new AstExprStmt{
                    fl, savep,
                    new AstCond{fl,
                                new AstEq{fl, new AstVarRef{fl, tmpp, VAccess::READ},
                                          truthConstant(bip, decisive)},
                                truthConstant(bip, decisive), resultp}};
            }
            bip->replaceWith(resultp);
            VL_DO_DANGLING(bip->deleteTree(), bip);
            return true;
        }
        if (AstNodeBiop* const bip = VN_CAST(nodep, NodeBiop)) {
            if (encodeVectorComparison(bip, negate)) return true;
        }
        AstNodeExpr* const knownp = comparisonKnownp(nodep);
        if (!knownp) return false;
        VNRelinker relinker;
        nodep->unlinkFrBack(&relinker);
        AstNodeExpr* valuep = nodep;
        AstAssign* savep = nullptr;
        if (!nodep->isPure()) {
            // Evaluate an impure comparator operand even when its peer is released.
            AstVar* tmpp = nullptr;
            savep = saveConditionValue(nodep, ftaskp, tmpp);
            valuep = new AstVarRef{fl, tmpp, VAccess::READ};
        }
        AstNodeExpr* resultp
            = new AstCond{fl, knownp, encodeKnownBoolean(valuep, negate), truthConstant(nodep, 1)};
        if (savep) resultp = new AstExprStmt{fl, savep, resultp};
        relinker.relink(resultp);
        return true;
    }
    void visit(AstIf* nodep) override {
        if (m_graphing) m_booleanConditions.emplace_back(nodep, nullptr);
        visit(static_cast<AstNode*>(nodep));
    }
    void visit(AstEqCase* nodep) override { visitCaseEq(nodep, false); }
    void visit(AstNeqCase* nodep) override { visitCaseEq(nodep, true); }
    void visit(AstEqWild* nodep) override { visitEqNeqWild(nodep); }
    void visit(AstNeqWild* nodep) override { visitEqNeqWild(nodep); }

    void visit(AstCountBits* nodep) override {
        std::array<bool, 3> dropop;
        dropop[0] = VN_IS(nodep->rhsp(), Const) && VN_AS(nodep->rhsp(), Const)->num().isAnyZ();
        dropop[1] = VN_IS(nodep->thsp(), Const) && VN_AS(nodep->thsp(), Const)->num().isAnyZ();
        dropop[2] = VN_IS(nodep->fhsp(), Const) && VN_AS(nodep->fhsp(), Const)->num().isAnyZ();
        UINFO(4, " COUNTBITS(" << dropop[0] << dropop[1] << dropop[2] << " " << nodep);
        if (m_graphing) {
            iterateAndNextNull(nodep->lhsp());
            if (!dropop[0]) iterateAndNextNull(nodep->rhsp());
            if (!dropop[1]) iterateAndNextNull(nodep->thsp());
            if (!dropop[2]) iterateAndNextNull(nodep->fhsp());
        } else {
            AstNodeExpr* nonXp = nullptr;
            if (!dropop[0]) {
                nonXp = nodep->rhsp();
            } else if (!dropop[1]) {
                nonXp = nodep->thsp();
            } else if (!dropop[2]) {
                nonXp = nodep->fhsp();
            }
            // Replace 'z with non-Z
            if (dropop[0] || dropop[1] || dropop[2]) {
                // Unsupported: A $countones('0) should compare with the enables, but we don't
                // do so at present, we only compare if there is a z in the equation. Otherwise
                // we'd need to attach an enable to every signal, then optimize them away later
                // when we determine the signal has no tristate
                const AstVarRef* const varrefp = VN_CAST(nodep->lhsp(), VarRef);  // Input variable
                if (!varrefp) {
                    nodep->v3warn(E_UNSUPPORTED, "Unsupported LHS tristate construct: "
                                                     << nodep->prettyTypeNameQ());
                    return;
                }
                // If any drops, we need to add in the count of Zs (from __en)
                UINFO(4, " COUNTBITS('z)-> " << nodep);
                AstNodeExpr* const enp = newEnVarRefp(varrefp);
                VNRelinker relinkHandle;
                nodep->unlinkFrBack(&relinkHandle);
                AstNodeExpr* newp = new AstCountOnes{nodep->fileline(), enp};
                if (nonXp) {  // Need to still count '0 or '1 or 'x's
                    if (dropop[0]) {
                        nodep->rhsp()->unlinkFrBack()->deleteTree();
                        nodep->rhsp(nonXp->cloneTreePure(true));
                    }
                    if (dropop[1]) {
                        nodep->thsp()->unlinkFrBack()->deleteTree();
                        nodep->thsp(nonXp->cloneTreePure(true));
                    }
                    if (dropop[2]) {
                        nodep->fhsp()->unlinkFrBack()->deleteTree();
                        nodep->fhsp(nonXp->cloneTreePure(true));
                    }
                    newp = new AstAdd{nodep->fileline(), nodep, newp};
                } else {
                    pushDeletep(nodep);  // TODO: looks dubious that we still iterate this below...
                }
                UINFOTREE(9, newp, "", "countout");
                relinkHandle.relink(newp);
            }
            iterateChildren(nodep);
        }
    }
    void visit(AstPull* nodep) override {
        UINFO(9, dbgState() << nodep);
        AstVarRef* varrefp = nullptr;
        if (VN_IS(nodep->lhsp(), VarRef)) {
            varrefp = VN_AS(nodep->lhsp(), VarRef);
        } else if (VN_IS(nodep->lhsp(), Sel)
                   && VN_IS(VN_AS(nodep->lhsp(), Sel)->fromp(), VarRef)) {
            varrefp = VN_AS(VN_AS(nodep->lhsp(), Sel)->fromp(), VarRef);
        }
        if (!varrefp) {
            UINFOTREE(4, nodep, "", "");
            nodep->v3warn(E_UNSUPPORTED, "Unsupported pullup/down (weak driver) construct.");
        } else {
            if (m_graphing) {
                VL_RESTORER(m_logicp);
                m_logicp = nodep;
                varrefp->access(VAccess::WRITE);
                m_tgraph.setTristate(nodep);
                associateLogic(nodep, varrefp->varp());
            } else {
                // Replace any pullup/pulldowns with assignw logic and set the
                // direction of the pull in the var aux data.  A pull on a
                // constant part select is recorded per bit, so different bits
                // of a bus may be pulled in opposite directions.  Otherwise
                // the pull applies to all bits of the variable.
                varrefp->access(VAccess::WRITE);
                m_tgraph.didProcess(nodep);
                m_tgraph.didProcess(varrefp->varp());
                const AstSel* const selp = VN_CAST(nodep->lhsp(), Sel);
                const AstConst* const lsbp = selp ? VN_CAST(selp->lsbp(), Const) : nullptr;
                if (lsbp) {
                    const int lsb = lsbp->toSInt();
                    for (int i = 0; i < selp->widthConst(); ++i) {
                        setBitPullDirection(varrefp->varp(), lsb + i, nodep->direction());
                    }
                } else {
                    setPullDirection(varrefp->varp(), nodep);
                }
            }
        }
        if (!m_graphing) {
            nodep->unlinkFrBack();
            // Node must persist as var aux data points to it
            VL_DO_DANGLING(pushDeletep(nodep), nodep);
        }
    }

    void iteratePinGuts(AstPin* nodep) {
        if (m_graphing) {
            VL_RESTORER(m_logicp);
            m_logicp = nodep;
            if (nodep->exprp()) {
                associateLogic(nodep->exprp(), nodep);
                associateLogic(nodep, nodep->exprp());
            }
            iterateChildren(nodep);
        } else {
            // All heavy lifting completed in graph visitor.
            if (nodep->exprp()) m_tgraph.didProcess(nodep);
            iterateChildren(nodep);
        }
    }

    // .tri(SEL(trisig,x)) becomes
    //   INPUT:   -> (VARREF(trisig__pinin)),
    //               trisig__pinin = SEL(trisig,x)       // via pinReconnectSimple
    //   OUTPUT:  -> (VARREF(trisig__pinout))
    //               SEL(trisig,x) = trisig__pinout
    //                                  ^-- ->user1p() == trisig__pinen
    //   ENABLE:  -> (VARREF(trisig__pinen)
    // Added complication is the signal may be an output/inout or just
    // input with tie off (or not) up top
    //     PIN  PORT    NEW PORTS AND CONNECTIONS
    //     N/C  input   in(from-resolver), __en(to-resolver-only), __out(to-resolver-only)
    //     N/C  inout   Spec says illegal
    //     N/C  output  Unsupported; Illegal?
    //     wire input   in(from-resolver-with-wire-value), __en(from-resolver-wire),
    //                     __out(to-resolver-only)
    //     wire inout   in, __en, __out
    //     wire output  in, __en, __out
    //     const input  in(from-resolver-with-const-value), __en(from-resolver-const),
    //                     __out(to-resolver-only)
    //     const inout  Spec says illegal
    //     const output Unsupported; Illegal?
    // Visit operands whose bits can pass a floating value through the expression.
    template <typename T_Func>
    static void forEachDriveOperand(AstNodeExpr* exprp, const T_Func& func) {
        if (AstSel* const selp = VN_CAST(exprp, Sel)) {
            forEachDriveOperand(selp->fromp(), func);
        } else if (AstCond* const condp = VN_CAST(exprp, Cond)) {
            forEachDriveOperand(condp->thenp(), func);
            forEachDriveOperand(condp->elsep(), func);
        } else if (AstConcat* const concatp = VN_CAST(exprp, Concat)) {
            forEachDriveOperand(concatp->lhsp(), func);
            forEachDriveOperand(concatp->rhsp(), func);
        } else if (AstReplicate* const repp = VN_CAST(exprp, Replicate)) {
            forEachDriveOperand(repp->srcp(), func);
        } else if (VN_IS(exprp, Extend) || VN_IS(exprp, ExtendS)) {
            forEachDriveOperand(VN_AS(exprp, NodeUniop)->lhsp(), func);
        } else if (AstNodeStream* const streamp = VN_CAST(exprp, NodeStream)) {
            forEachDriveOperand(streamp->lhsp(), func);
        } else if (AstExprStmt* const stmtp = VN_CAST(exprp, ExprStmt)) {
            forEachDriveOperand(stmtp->resultp(), func);
        } else {
            func(exprp);
        }
    }
    void markInputSenseSources(AstNodeExpr* exprp) {
        forEachDriveOperand(exprp, [&](AstNodeExpr* operandp) {
            if (AstVarRef* const refp = VN_CAST(operandp, VarRef)) {
                AstVar* const varp = refp->varp();
                if (!canHoldZ(varp) || !(varp->isNet() || varp->isIO())) return;
                if (!varp->isIO() && !m_aliasMasks.count(varp)) m_tgraph.setTristate(varp);
                m_senseOperands.insert(refp);
                m_tgraph.setTristate(refp);
            }
        });
    }
    AstVarRef* newInputSensep(AstVarRef* refp) {
        FileLine* const fl = refp->fileline();
        AstVar* const sensep = new AstVar{fl, VVarType::MODULETEMP,
                                          "__VinputSense" + cvtToStr(m_unique++), refp->dtypep()};
        sensep->isContinuously(true);
        m_modp->addStmtsp(sensep);
        // Keep the unresolved read off-tree until all local drivers and pulls are known.
        m_senseAssignments.push_back(
            new AstAssignW{fl, new AstVarRef{fl, sensep, VAccess::WRITE}, refp->cloneTree(false)});
        return new AstVarRef{fl, sensep, VAccess::READ};
    }
    void resolveInputSenses() {
        for (AstAssignW* const assignp : m_senseAssignments) {
            AstVarRef* const refp = VN_AS(assignp->rhsp(), VarRef);
            AstVar* const varp = refp->varp();
            const bool canFloat = canHoldZ(varp)
                                  && (varp->isIO() || varp->isNet() || m_tgraph.isTristate(varp)
                                      || hasHierVariableDriver(varp) || m_forceEnVars.count(varp));
            AstNodeExpr* const maskp
                = canFloat ? getEnExprBasedOnOriginalp(refp) : newAllZerosOrOnes(refp, true);
            refp->replaceWith(maskp);
            VL_DO_DANGLING(refp->deleteTree(), refp);
            m_modp->addStmtsp(new AstAlways{assignp});
        }
        m_senseAssignments.clear();
        m_senseOperands.clear();
    }
    void connectSensedInput(AstPin* pinp, AstVar* enPortp) {
        FileLine* const flp = pinp->fileline();
        enPortp->varType2In();
        // An omitted input may have a pull value from the module's unconnected_drive directive.
        if (!pinp->exprp()) V3Inst::pinReconnectSimple(pinp, m_cellp, false);
        if (!pinp->exprp()) {
            V3Number z{pinp, enPortp->width()};
            z.setAllBitsZ();
            pinp->exprp(new AstConst{flp, z});
        }
        AstNodeExpr* maskp;
        AstVarRef* const actualp = VN_CAST(pinp->exprp(), VarRef);
        if (m_modp->isTop() && actualp && actualp->varp()->isPrimaryIO()) {
            // The native model can drive the data and its high-impedance mask independently.
            AstVar* const enVarp = new AstVar{flp, VVarType::MODULETEMP,
                                              pinp->name() + "__en" + cvtToStr(m_unique++),
                                              VFlagBitPacked{}, enPortp->width()};
            enVarp->defaultDrivenMask(true);
            enVarp->sigUserRWPublic(true);
            m_modp->addStmtsp(enVarp);
            maskp = new AstVarRef{flp, enVarp, VAccess::READ};
        } else if (AstConst* const cp = VN_CAST(pinp->exprp(), Const)) {
            maskp = getNonZConstp(cp);
        } else {
            AstAssignW* const assignp = V3Inst::pinReconnectSimple(pinp, m_cellp, true);
            AstVarRef* const refp = VN_AS(pinp->exprp(), VarRef);
            if (assignp) {
                // Buffer the value once, and let the normal assignment lowering compute its mask.
                m_tgraph.setTristate(refp->varp());
                markInputSenseSources(assignp->rhsp());
            } else if (canHoldZ(refp->varp()) && refp->varp()->isNet() && !refp->varp()->isIO()
                       && !m_aliasMasks.count(refp->varp())) {
                m_tgraph.setTristate(refp->varp());
            }
            maskp = newInputSensep(refp);
        }
        AstPin* const enPinp = new AstPin{flp, pinp->pinNum(), enPortp->name(), maskp};
        enPinp->modVarp(enPortp);
        enPinp->user2Or(U2_BOTH);
        pinp->addNextHere(enPinp);
        pinp->user2Or(U2_BOTH);
    }
    struct PortSlice final {
        AstVar* const netp;
        const int netLsb;
        const int portLsb;
        const int width;
    };
    static bool collectPortSlices(const AstNodeExpr* exprp, int lsb, int width, int portLsb,
                                  std::vector<PortSlice>& slices) {
        if (lsb < 0 || lsb > exprp->width() - width) return false;
        if (const AstVarRef* const refp = VN_CAST(exprp, VarRef)) {
            if (!refp->varp()->isNetOrImplicitInout()) return false;
            slices.push_back({refp->varp(), lsb, portLsb, width});
            return true;
        }
        if (const AstSel* const selp = VN_CAST(exprp, Sel)) {
            return VN_IS(selp->lsbp(), Const) && selp->lsbConst() >= 0
                   && selp->lsbConst() <= selp->fromp()->width() - selp->width()
                   && collectPortSlices(selp->fromp(), selp->lsbConst() + lsb, width, portLsb,
                                        slices);
        }
        if (const AstConcat* const concatp = VN_CAST(exprp, Concat)) {
            const int right = std::min(width, std::max(0, concatp->rhsp()->width() - lsb));
            return (!right || collectPortSlices(concatp->rhsp(), lsb, right, portLsb, slices))
                   && (right == width
                       || collectPortSlices(concatp->lhsp(),
                                            lsb + right - concatp->rhsp()->width(), width - right,
                                            portLsb + right, slices));
        }
        return false;
    }
    static AstNodeExpr* projectStrength(FileLine* fl, AstVar* varp, const PortSlice& slice) {
        AstNodeExpr* valuep = new AstVarRef{fl, varp, VAccess::READ};
        if (slice.width != varp->width()) {
            valuep = new AstSel{fl, valuep, slice.portLsb, slice.width};
        }
        if (slice.netLsb) {
            valuep = new AstConcat{fl, valuep,
                                   new AstConst{fl, AstConst::WidthedValue{}, slice.netLsb, 0}};
        }
        const int highWidth = slice.netp->width() - slice.netLsb - slice.width;
        if (highWidth) {
            valuep = new AstConcat{fl, new AstConst{fl, AstConst::WidthedValue{}, highWidth, 0},
                                   valuep};
        }
        return valuep;
    }
    bool connectStrengthPorts(AstPin* pinp) {
        const auto it = m_strengthPorts.find(pinp->modVarp());
        AstNodeExpr* const actualp = VN_CAST(pinp->exprp(), NodeExpr);
        std::vector<PortSlice> slices;
        if (it == m_strengthPorts.end() || !actualp || actualp->width() != pinp->modVarp()->width()
            || !collectPortSlices(actualp, 0, actualp->width(), 0, slices)) {
            return false;
        }
        FileLine* const fl = pinp->fileline();
        const auto connect = [&](AstVar* portp) {
            AstVar* const valuep = new AstVar{
                fl, VVarType::MODULETEMP, portp->name() + cvtToStr(m_unique++), portp->dtypep()};
            m_modp->addStmtsp(valuep);
            AstPin* const newp
                = new AstPin{fl, 0, portp->name(), new AstVarRef{fl, valuep, VAccess::WRITE}};
            newp->modVarp(portp);
            newp->user2Or(U2_BOTH);
            pinp->addNextHere(newp);
            return valuep;
        };
        for (const StrengthPort& port : it->second) {
            AstVar* const datap = connect(port.datap);
            AstVar* const enablep = connect(port.enablep);
            for (const PortSlice& slice : slices) {
                AstAssignW* const assignp
                    = new AstAssignW{fl, new AstVarRef{fl, slice.netp, VAccess::WRITE},
                                     new AstBufIf1{fl, projectStrength(fl, enablep, slice),
                                                   projectStrength(fl, datap, slice)}};
                assignp->strengthSpecp(new AstStrengthSpec{fl, port.strength, port.strength});
                m_modp->addStmtsp(new AstAlways{assignp});
            }
        }
        return true;
    }
    void visit(AstPin* nodep) override {
        if (m_graphing) {
            if (nodep->user2() & U2_GRAPHING) return;  // This pin is already expanded
            nodep->user2Or(U2_GRAPHING);
            // Find child module's new variables.
            AstVar* const enModVarp = static_cast<AstVar*>(nodep->modVarp()->user1p());
            if (!enModVarp) {
                // May have an output only that later connects to a tristate, so simplify now.
                V3Inst::pinReconnectSimple(nodep, m_cellp, false);
                iteratePinGuts(nodep);
                return;  // No __en signals on this pin
            }
            // A hierarchical read may request a local enable on an output. With no
            // parent connection and no separate output driver, the value and mask stay local.
            if (!nodep->exprp() && nodep->modVarp()->direction().isOutput()
                && !m_varAux(nodep->modVarp()).outVarp) {
                return;
            }
            if (nodep->modVarp()->declDirection().isInput()
                && !m_varAux(nodep->modVarp()).outVarp) {
                connectSensedInput(nodep, enModVarp);
                return;
            }
            // Tristate exists:
            UINFO(9, dbgState() << nodep);
            UINFOTREE(9, nodep, "", "pin-pre");

            const bool connectedStrengths = connectStrengthPorts(nodep);
            // Empty/in-only; need Z to propagate
            const bool inDeclProcessing = (nodep->exprp()
                                           && nodep->modVarp()->direction() == VDirection::INPUT
                                           // Need to consider the original state
                                           // instead of current state as we converted
                                           // tristates to inputs, which do not want
                                           // to have this.
                                           && !nodep->modVarp()->declDirection().isWritable());
            if (!nodep->exprp()) {  // No-connect; covert to empty connection
                UINFO(5, "Unconnected pin terminate " << nodep);
                AstVar* const ucVarp = getCreateUnconnVarp(nodep, nodep->modVarp()->dtypep());
                nodep->exprp(new AstVarRef{nodep->fileline(), ucVarp,
                                           // We converted, so use declaration output state
                                           nodep->modVarp()->declDirection().isWritable()
                                               ? VAccess::WRITE
                                               : VAccess::READ});
                m_tgraph.setTristate(ucVarp);
                // We don't need a driver on the wire; the lack of one will default to tristate
            } else if (inDeclProcessing) {  // Not an input that was a converted tristate
                // Input only may have driver in underneath module which would stomp
                // the input value.  So make a temporary connection.
                const AstAssignW* const reAssignp
                    = V3Inst::pinReconnectSimple(nodep, m_cellp, true, true);
                UINFO(5, "Input pin buffering: " << reAssignp);
                m_tgraph.setTristate(reAssignp->lhsp());
            }

            // pinReconnectSimple needs to presume input or output behavior; we need both
            // Therefore, create the enable, output and separate input pin,
            // then pinReconnectSimple all
            // Create the output enable pin, connect to new signal
            AstVar* const enVarp = new AstVar{nodep->fileline(), VVarType::MODULETEMP,
                                              nodep->name() + "__en" + cvtToStr(m_unique++),
                                              VFlagBitPacked{}, enModVarp->width()};
            AstVar* const drivep = m_varAux(nodep->modVarp()).inputDriveEnp;
            AstVar* const enPortp = drivep ? drivep : enModVarp;
            const bool enFromParent = inDeclProcessing && !drivep;
            if (enFromParent) {
                enPortp->varType2In();
            } else {
                enPortp->varType2Out();
            }
            UINFO(9, "       newenv " << enVarp);
            AstPin* const enpinp
                = new AstPin{nodep->fileline(), nodep->pinNum(), enPortp->name(),
                             new AstVarRef{nodep->fileline(), enVarp,
                                           enFromParent ? VAccess::READ : VAccess::WRITE}};
            enpinp->modVarp(enPortp);
            UINFO(9, "       newpin " << enpinp);
            enpinp->user2Or(U2_BOTH);  // don't iterate the pin later
            nodep->addNextHere(enpinp);
            m_modp->addStmtsp(enVarp);
            UINFOTREE(9, enpinp, "", "pin-ena");

            // Create new output pin
            const AstAssignW* outAssignp = nullptr;  // If reconnected, the related assignment
            AstPin* outpinp = nullptr;
            AstVar* const outModVarp = m_varAux(nodep->modVarp()).outVarp;
            if (!outModVarp) {
                // At top, no need for __out as might be input only. Otherwise resolvable.
                if (!m_modp->isTop()) {
                    nodep->v3warn(E_UNSUPPORTED, "Unsupported: tristate in top-level IO: "
                                                     << nodep->prettyNameQ());
                }
            } else {
                AstNodeExpr* const outexprp = VN_AS(nodep->exprp(), NodeExpr)
                                                  ->cloneTreePure(false);  // Note has lvalue() set
                outpinp = new AstPin{nodep->fileline(), nodep->pinNum(),
                                     outModVarp->name(),  // should be {var}"__out"
                                     outexprp};
                outpinp->modVarp(outModVarp);
                UINFO(9, "       newpin " << outpinp);
                outpinp->user2Or(U2_BOTH);  // don't iterate the pin later
                nodep->addNextHere(outpinp);
                // Simplify
                if (inDeclProcessing) {  // Not an input that was a converted tristate
                    // The pin is an input, but we need an output
                    // The if() above is needed because the Visitor is
                    // simple, it will flip ArraySel's and such, but if the
                    // pin is an input the earlier reconnectSimple made it
                    // a VarRef without any ArraySel, etc
                    TristatePinVisitor{outexprp, m_tgraph, true};
                }
                UINFOTREE(9, outpinp, "", "pin-opr");
                outAssignp = V3Inst::pinReconnectSimple(outpinp, m_cellp,
                                                        true);  // Note may change outpinp->exprp()
                UINFOTREE(9, outpinp, "", "pin-out");
                UINFOTREE(9, outAssignp, "", "pin-oas");
                // Must still iterate the outAssignp, as need to build output equation
            }

            // Existing pin becomes an input, and we mark each resulting signal as tristate
            const TristatePinVisitor visitor{nodep->exprp(), m_tgraph, false};
            const auto senseIt = m_hierReads.find(nodep->modVarp());
            if (readsResolvedPort(nodep->modVarp()) && senseIt != m_hierReads.end()
                && senseIt->second.senseEnp) {
                connectParentSense(nodep->modVarp(), m_cellp, VN_AS(nodep->exprp(), NodeExpr),
                                   enVarp);
            }
            if (nodep->modVarp()->declDirection().isOutput()) {
                TristateStreamReadVisitor::apply(VN_AS(nodep->exprp(), NodeExpr), m_modp,
                                                 m_unique);
            }
            if (outpinp && nodep->modVarp()->declDirection().isOutput()
                && nodep->exprp()->width() != nodep->modVarp()->width()) {
                AstVar* const dataVarp = VN_AS(outpinp->exprp(), VarRef)->varp();
                nodep->exprp(
                    outputReadback(VN_AS(nodep->exprp()->unlinkFrBack(), NodeExpr), dataVarp));
            }
            const AstNode* const inAssignp = V3Inst::pinReconnectSimple(
                nodep, m_cellp, true);  // Note may change nodep->exprp()
            if (drivep) {
                AstVar* const actualp = VN_AS(nodep->exprp(), VarRef)->varp();
                AstVarRef* const maskp = new AstVarRef{
                    nodep->fileline(), getCreateEnVarp(actualp, false), VAccess::READ};
                AstPin* const sensePinp
                    = new AstPin{nodep->fileline(), nodep->pinNum(), enModVarp->name(), maskp};
                sensePinp->modVarp(enModVarp);
                sensePinp->user2Or(U2_BOTH);
                nodep->addNextHere(sensePinp);
            }
            UINFOTREE(9, nodep, "", "pin-in:");
            UINFOTREE(9, inAssignp, "", "pin-as:");

            // Connect enable to output signal
            AstVarRef* exprrefp;  // Tristate variable that the Pin's expression refers to
            if (!outAssignp) {
                if (!outpinp) {
                    exprrefp = nullptr;  // Primary input only
                } else {
                    // pinReconnect should have converted this
                    exprrefp = VN_CAST(outpinp->exprp(), VarRef);
                    if (!exprrefp) {
                        nodep->v3warn(E_UNSUPPORTED, "Unsupported tristate port expression: "
                                                         << nodep->exprp()->prettyTypeNameQ());
                    }
                }
            } else {
                // Reconnection may resize the port value before writing the actual.
                // Attach the source-width enable before the same select or extension.
                AstNodeExpr* valuep = outAssignp->rhsp();
                if (AstSel* const selp = VN_CAST(valuep, Sel)) {
                    valuep = selp->fromp();
                } else if (VN_IS(valuep, Extend) || VN_IS(valuep, ExtendS)) {
                    valuep = VN_AS(valuep, NodeUniop)->lhsp();
                }
                exprrefp = VN_CAST(valuep, VarRef);
                // Tristate stream data, enables, and pulls require matching widths.
                if (VN_IS(outAssignp->lhsp(), NodeStream)
                    && outAssignp->lhsp()->width() != outAssignp->rhsp()->width()) {
                    outAssignp->lhsp()->v3warn(
                        E_UNSUPPORTED,
                        "Unsupported: Tristate streaming port connection with width mismatch.");
                    exprrefp = nullptr;
                } else if (!exprrefp) {
                    nodep->v3warn(E_UNSUPPORTED, "Unsupported tristate port expression: "
                                                     << nodep->exprp()->prettyTypeNameQ());
                }
            }
            if (exprrefp) {
                UINFO(9, "outref " << exprrefp);
                // Mark as now tristated; iteration will pick it up from there
                if (connectedStrengths) {
                    // The strength-specific connections already drive this actual.
                    exprrefp->user1p(newAllZerosOrOnes(exprrefp->varp(), false));
                } else {
                    exprrefp->user1p(new AstVarRef{nodep->fileline(), enVarp, VAccess::READ});
                }
                if (!outAssignp) {
                    mapInsertLhsVarRef(exprrefp);  // insertTristates will convert
                    //                     // to a varref to the __out# variable
                }  // else the assignment deals with the connection

                // Propagate any pullups/pulldowns upwards if necessary
                propagatePulls(exprrefp, m_varAux(nodep->modVarp()));
                if (outAssignp) propagatePulls(outAssignp->lhsp(), m_varAux(nodep->modVarp()));
            }
            // Don't need to visit the created assigns, as it was added at
            // the end of the next links and normal iterateChild recursion
            // will come back to them eventually.
            // Mark the original signal as tristated
            iteratePinGuts(nodep);
        }
        // Not graph building
        else {
            if (nodep->user2() & U2_NONGRAPH) return;  // This pin is already expanded
            nodep->user2Or(U2_NONGRAPH);
            UINFO(9, " " << nodep);
            iteratePinGuts(nodep);
        }
    }

    // Select indices, repetition counts and conditions do not pass through a data mask.
    static const AstNode* driveOperandRootp(const AstNodeVarRef* refp) {
        for (const AstNode* exprp = refp;; exprp = exprp->backp()) {
            const AstNode* const parentp = exprp->backp();
            if (VN_IS(parentp, Concat) || VN_IS(parentp, Extend) || VN_IS(parentp, ExtendS)) {
                continue;
            }
            if (const AstReplicate* const repp = VN_CAST(parentp, Replicate)) {
                if (exprp == repp->srcp()) continue;
            }
            if (const AstExprStmt* const stmtp = VN_CAST(parentp, ExprStmt)) {
                if (exprp == stmtp->resultp()) continue;
            }
            if (const AstSel* const selp = VN_CAST(parentp, Sel)) {
                if (exprp == selp->fromp()) continue;
            } else if (const AstNodeStream* const streamp = VN_CAST(parentp, NodeStream)) {
                if (exprp == streamp->lhsp()) continue;
            } else if (const AstCond* const condp = VN_CAST(parentp, Cond)) {
                if (exprp == condp->thenp() || exprp == condp->elsep()) continue;
            }
            return exprp;
        }
    }

    static bool observesHierDrive(const AstVarXRef* refp) {
        const AstNode* const rootp = driveOperandRootp(refp);
        const AstNode* const parentp = rootp->backp();
        if (const AstNodeAssign* const assignp = VN_CAST(parentp, NodeAssign)) {
            return (VN_IS(assignp, AssignW) || VN_IS(assignp, AssignForce))
                   && assignp->rhsp() == rootp;
        }
        if (VN_IS(parentp, EqCase) || VN_IS(parentp, NeqCase)) {
            const AstNodeBiop* const cmpp = VN_AS(parentp, NodeBiop);
            const AstConst* const constantp = VN_CAST(cmpp->lhsp(), Const);
            return rootp == cmpp->rhsp() && constantp && constantp->num().hasZ();
        }
        return false;
    }

    // Only the data operands of wiring expressions can pass a floating bit through.
    // In particular, reading a floating input for arithmetic or as a select index
    // must not give the result a floating drive mask.
    bool forwardsResolvedDrive(const AstNodeVarRef* refp) const {
        if (!VN_IS(m_assignp, AssignW)) return false;
        AstVar* const varp = refp->varp();
        if (m_aliasMasks.count(varp)) return driveOperandRootp(refp) == m_assignp->rhsp();
        // A hierarchical read carries the resolved mask of its declaration into the assignment.
        const AuxAstVar* const auxp = m_varAux.tryGet(varp);
        const bool hierRead = VN_IS(refp, VarXRef)
                              && (m_hierReads.count(varp) || (auxp && auxp->ifaceTristate))
                              && !m_provenDriven.count(varp);
        // The wrapper only exports a primary output. Its parent cannot contribute a drive.
        // Local tristate drivers still propagate through the normal assignment graph.
        const bool exportedOutput = m_modp->level() == 2 && VN_IS(refp, VarRef)
                                    && varp->isPlainOutputNet() && !varp->isForced()
                                    && !varp->isSigUserRWPublic();
        const bool parentDrive = !exportedOutput && useParentSense(varp);
        if (!hierRead && !m_openInputNets.count(varp) && !parentDrive) { return false; }
        return driveOperandRootp(refp) == m_assignp->rhsp();
    }

    void handleNodeVarRef(AstNodeVarRef* nodep) {
        UINFO(9, dbgState() << nodep);
        UASSERT_OBJ(nodep->varp(), nodep, "Unlinked");
        if (nodep == m_hierForceTargetp) return;
        if (m_graphing) {
            if (nodep->access().isReadOnly() && forwardsResolvedDrive(nodep)) {
                m_tgraph.setTristate(nodep);
            }
            if (nodep->access().isWriteOrRW()) associateLogic(nodep, nodep->varp());
            if (nodep->access().isReadOrRW()) associateLogic(nodep->varp(), nodep);
            // Plain writes must contribute alongside a floating driver, including writes
            // from a task in the interface or a different module. An external write to
            // an ordinary module's tristate net is diagnosed in insertTristates.
            if (nodep->access().isWriteOrRW() && (VN_IS(nodep, VarXRef) || VN_IS(m_modp, Iface))
                && (m_varAux(nodep->varp()).ifaceTristate
                    || (VN_IS(nodep, VarXRef) && nodep->varp()->user1p()))) {
                m_tgraph.setTristate(nodep->varp());
            }
        } else {
            if (nodep->user2() & U2_NONGRAPH) return;  // Processed
            nodep->user2Or(U2_NONGRAPH);
            // Detect all var lhs drivers and adds them to the
            // VarMap so that after the walk through the module we can expand
            // any tristate logic on the driver.
            if (nodep->access().isWriteOrRW() && m_tgraph.isTristate(nodep->varp())) {
                UINFO(9, "     Ref-to-lvalue " << nodep);
                if (m_inAlias) {
                    if (nodep->varp()->direction().isAny()) {
                        nodep->v3warn(E_UNSUPPORTED, "Unsupported: Port as alias argument: "
                                                         << nodep->prettyNameQ());
                    } else {
                        nodep->v3warn(E_UNSUPPORTED,
                                      "Unsupported: Tristate variable referenced in alias: "
                                          << nodep->prettyNameQ());
                    }
                    return;
                }
                UASSERT_OBJ(!nodep->access().isRW(), nodep, "Tristate unexpected on R/W access");
                m_tgraph.didProcess(nodep);
                mapInsertLhsVarRef(nodep);
            } else if (nodep->access().isReadOnly()
                       // Not already processed, nor varref from visit(AstPin) creation
                       && !nodep->user1p()
                       // Reference to another tristate variable
                       && (m_tgraph.isTristate(nodep->varp()) || m_tgraph.isTristate(nodep)
                           || (VN_IS(nodep, VarXRef) && m_hierReads.count(nodep->varp()))
                           || hasHierVariableDriver(nodep->varp()))
                       // and in a position where it feeds upstream to another tristate
                       && m_tgraph.feedsTri(nodep)) {
                // Then propagate the enable from the original variable
                m_tgraph.didProcess(nodep);
                UINFO(9, "     Ref-to-tri " << nodep);
                FileLine* const fl = nodep->fileline();
                if (AstVarXRef* const xrefp = VN_CAST(nodep, VarXRef)) {
                    nodep->user1p(hierReadEnablep(xrefp));
                } else if (m_aliasMasks.count(nodep->varp())) {
                    nodep->user1p(
                        new AstVarRef{fl, m_aliasMasks.at(nodep->varp()), VAccess::READ});
                } else if (m_senseOperands.count(nodep)
                           || (nodep->varp()->isNet() && m_tgraph.forwardsDrive(nodep))) {
                    nodep->user1p(newInputSensep(VN_AS(nodep, VarRef)));
                } else {
                    nodep->user1p(
                        new AstVarRef{fl, localReadEnablep(nodep->varp()), VAccess::READ});
                }
            }
        }
    }

    void visit(AstVarRef* nodep) override { handleNodeVarRef(nodep); }
    void visit(AstVarXRef* nodep) override { handleNodeVarRef(nodep); }

    static AstNodeVarRef* forceBasep(AstNodeExpr* lhsp) {
        while (AstSel* const selp = VN_CAST(lhsp, Sel)) {
            if (!VN_IS(selp->lsbp(), Const)) return nullptr;
            lhsp = selp->fromp();
        }
        return VN_CAST(lhsp, NodeVarRef);
    }
    AstVar* forceEnablep(AstNodeExpr* lhsp) {
        const AstNodeVarRef* const refp = forceBasep(lhsp);
        if (!refp) {
            AstNodeVarRef* const basep = VN_CAST(lhsp->getVAccessTargetRecurse(), NodeVarRef);
            if (!basep || basep->varp()->isNet() || basep->varp()->isIO()) return nullptr;
            const auto it = m_resolvedArrays.find(basep->varp());
            if (it == m_resolvedArrays.end()
                || !it->second.variableElements.count(constantArrayIndex(basep)))
                return nullptr;
            AstVar* const maskp = arrayMaskp(basep->varp());
            maskp->isContinuously(true);
            maskp->setForcedByCode();
            return maskp;
        }
        const auto alias = m_aliasMasks.find(refp->varp());
        if (alias != m_aliasMasks.end()) {
            // Releasing a net restores its ordinary drive mask.
            alias->second->isContinuously(true);
            alias->second->setForcedByCode();
            return alias->second;
        }
        const auto it = m_forceEnVars.find(refp->varp());
        return it == m_forceEnVars.end() ? nullptr : it->second;
    }
    static AstNodeExpr* newEnableLhsp(AstNodeExpr* lhsp, AstVar* enp) {
        AstNodeExpr* const targetp = lhsp->cloneTree(false);
        AstNodeVarRef* const enableRefp = VN_AS(targetp->getVAccessTargetRecurse(), NodeVarRef);
        enableRefp->varp(enp);
        enableRefp->name(enp->name());
        // This reference drives the already lowered force mask. Its write is
        // handled by V3Force and does not participate in ordinary resolution.
        enableRefp->user2Or(U2_NONGRAPH);
        return targetp;
    }
    void retargetForceData(AstNodeExpr* lhsp) {
        AstNodeVarRef* const refp = VN_AS(lhsp->getVAccessTargetRecurse(), NodeVarRef);
        const auto it = m_forceDataVars.find(refp->varp());
        if (it == m_forceDataVars.end()) return;
        refp->varp(it->second);
        refp->name(it->second->name());
    }
    void visitOrdinaryForce(AstNode* nodep, AstNodeExpr* lhsp) {
        // A force overrides the resolved value. It is not a continuous driver in the
        // referring module. Still visit the RHS and any indices on the target.
        if (!m_graphing) recordArrayForce(lhsp, nodep);
        VL_RESTORER(m_hierForceTargetp);
        m_hierForceTargetp = VN_CAST(lhsp->getVAccessTargetRecurse(), VarXRef);
        visit(nodep);
    }
    void visit(AstAssignForce* nodep) override {
        AstVar* const enp = forceEnablep(nodep->lhsp());
        if (!enp) {
            visitOrdinaryForce(nodep, nodep->lhsp());
            return;
        }
        VL_RESTORER(m_logicp);
        m_logicp = nodep;
        if (m_graphing) markInputSenseSources(nodep->rhsp());
        iterate(nodep->rhsp());
        if (m_graphing) {
            associateLogic(nodep->rhsp(), nodep);
            m_tgraph.setTristate(nodep);
        } else {
            m_tgraph.didProcess(nodep);
            AstNodeExpr* const maskp = getEnp(nodep->rhsp());
            nodep->rhsp()->user1p(nullptr);
            nodep->addNextHere(
                new AstAssignForce{nodep->fileline(), newEnableLhsp(nodep->lhsp(), enp), maskp});
            recordArrayForce(nodep->lhsp(), nodep->nextp());
            retargetForceData(nodep->lhsp());
        }
    }
    void visit(AstRelease* nodep) override {
        if (AstVar* const enp = forceEnablep(nodep->lhsp())) {
            if (!m_graphing) {
                nodep->addNextHere(
                    new AstRelease{nodep->fileline(), newEnableLhsp(nodep->lhsp(), enp)});
                recordArrayForce(nodep->lhsp(), nodep->nextp());
                retargetForceData(nodep->lhsp());
            }
        } else {
            visitOrdinaryForce(nodep, nodep->lhsp());
        }
    }
    void visit(AstVar* nodep) override {
        iterateChildren(nodep);
        UINFO(9, dbgState() << nodep);
        if (m_graphing) {
            // If tri0/1 force a pullup
            if (nodep->user2() & U2_GRAPHING) return;  // Already processed
            nodep->user2Or(U2_GRAPHING);

            if (nodep->isPulldown() || nodep->isPullup()) {
                AstNode* const newp = new AstPull{
                    nodep->fileline(), new AstVarRef{nodep->fileline(), nodep, VAccess::WRITE},
                    nodep->isPullup()};
                UINFO(9, "       newpul " << newp);
                nodep->addNextHere(newp);
                // We'll iterate on the new AstPull later
            }
            const bool partialDrive = needsDriveCoverage(nodep) && !m_varAux(nodep).fullyWritten;
            if (nodep->isInout() || nodep->hasCollapsedOutputForce() || m_varAux(nodep).hierDriver
                || partialDrive
                || m_varAux(nodep).virtualWrite
                // A forced input imports its mask and has no driver to export.
                || (m_forceEnVars.count(nodep) && !nodep->isInput())) {
                UINFO(9, "  setTristate-inout " << nodep);
                m_tgraph.setTristate(nodep);
            }
        } else {  // !graphing
            if (m_tgraph.isTristate(nodep)) {
                // nodep->isPulldown() || nodep->isPullup() handled in TristateGraphVisitor
                m_tgraph.didProcess(nodep);
            }
        }
    }

    void visit(AstNodeModule* nodep) override {
        // Interfaces are processed first in the constructor; skip the duplicate visit
        // during the later iterateChildrenBackwardsConst() pass over all modules.
        if (m_processedIfaces && VN_IS(nodep, Iface)) return;
        UINFO(8, dbgState() << nodep);
        VL_RESTORER(m_modp);
        VL_RESTORER(m_graphing);
        VL_RESTORER(m_unique);
        VL_RESTORER_CLEAR(m_lhsmap);
        VL_RESTORER_CLEAR(m_assigns);
        VL_RESTORER_CLEAR(m_booleanConditions);
        VL_RESTORER_CLEAR(m_assignEnps);
        VL_RESTORER_CLEAR(m_proceduralEnables);
        // Not preserved, needs pointer instead: TristateGraph origTgraph = m_tgraph;
        UASSERT_OBJ(m_tgraph.empty(), nodep, "Unsupported: NodeModule under NodeModule");

        // Clear state
        m_graphing = false;
        m_tgraph.clearAndCheck();
        m_unique = 0;
        m_logicp = nullptr;
        m_modp = nodep;
        // Walk the graph, finding all variables and tristate constructs
        m_graphing = true;
        UINFO(9, dbgState() << "graphing mod " << nodep);
        iterateChildren(nodep);
        m_graphing = false;
        UINFO(9, dbgState() << "processing mod " << nodep);

        // Merge the assignments for very Wired net LHS : wor, trior, wand and triand
        mergeWiredNetsAssignments();
        // Remove all assignments not stronger than the strongest uniform constant
        removeAssignmentsNotStrongerThanUniformConstant();
        // Use graph to find tristate signals
        m_tgraph.graphWalk(nodep);

        // Remove all assignments not stronger than the strongest non-tristate RHS
        removeAssignmentsNotStrongerThanNonTristate();

        for (const auto& condition : m_booleanConditions) {
            if (encodeCondition(condition.first->condp(), condition.second)) {
                // IEEE 12.4: only definitely true enters the then branch.
                AstNodeExpr* const truthp = condition.first->condp()->unlinkFrBack();
                condition.first->condp(new AstSel{truthp->fileline(), truthp, 1, 1});
            }
        }

        // Build the LHS drivers map for this module
        iterateChildren(nodep);
        resolveInputSenses();
        // Insert new logic for all tristates
        insertTristates(nodep);
        insertProceduralEnableAssignments(nodep);

        for (auto& assignEnp : m_assignEnps) {
            VL_DO_DANGLING(assignEnp.second->deleteTree(), assignEnp.second);
        }
        m_assignEnps.clear();

        m_tgraph.clearAndCheck();  // Recursion not supported
    }

    void visit(AstClass* nodep) override {
        // don't deal with classes
    }
    // Subroutines can read module drive masks at the point of use.  Only wiring
    // expressions with available masks can be lowered before subroutine inlining.
    bool hasSubroutineCaseEnable(AstNodeExpr* exprp) const {
        if (const AstNodeVarRef* const refp = VN_CAST(exprp, NodeVarRef)) {
            const AstVar* const varp = refp->varp();
            return VN_IS(varp->aboveLoopp(), NodeModule) || !canHoldZ(varp)
                   || m_snapshotMasks.count(refp->varp());
        }
        if (AstArraySel* const selp = VN_CAST(exprp, ArraySel)) {
            const AstNodeVarRef* const basep = arrayBasep(selp);
            return basep && m_resolvedArrays.count(basep->varp())
                   && selp->dtypep()->skipRefp()->isIntegralOrPacked();
        }
        if (AstSel* const selp = VN_CAST(exprp, Sel)) {
            return hasSubroutineCaseEnable(selp->fromp());
        }
        if (AstConcat* const concatp = VN_CAST(exprp, Concat)) {
            return hasSubroutineCaseEnable(concatp->lhsp())
                   && hasSubroutineCaseEnable(concatp->rhsp());
        }
        if (AstExtend* const extp = VN_CAST(exprp, Extend)) {
            return hasSubroutineCaseEnable(extp->lhsp());
        }
        return VN_IS(exprp, Const) || VN_IS(exprp, And) || VN_IS(exprp, Or) || VN_IS(exprp, LogAnd)
               || VN_IS(exprp, LogOr);
    }
    static bool isSnapshotLocal(const AstVar* varp) {
        return varp->lifetime().isAutomatic() && !varp->isIO() && !varp->isFuncReturn()
               && varp->dtypep()->skipRefp()->isIntegralOrPacked() && canHoldZ(varp);
    }

    // Only the data operand of a packed selection carries the high-impedance state.
    static AstVarRef* snapshotDestp(AstNodeExpr* exprp) {
        while (AstSel* const selp = VN_CAST(exprp, Sel)) {
            if (!selp->lsbp()->isPure()) return nullptr;
            exprp = selp->fromp();
        }
        return VN_CAST(exprp, VarRef);
    }

    // A four-state local keeps the drive mask from the time of its assignment.
    // Follow local copies backwards from comparisons, through blocking writes.
    void prepareSnapshots(AstNodeFTask* taskp) {
        std::vector<AstVar*> observed;
        taskp->foreach([&](AstNodeBiop* cmpp) {
            if (!VN_IS(cmpp, EqCase) && !VN_IS(cmpp, NeqCase)) return;
            const AstConst* const cp = VN_CAST(cmpp->lhsp(), Const);
            if (!cp || !cp->num().hasZ()) return;
            forEachDriveOperand(cmpp->rhsp(), [&](AstNodeExpr* operandp) {
                if (const AstVarRef* const refp = VN_CAST(operandp, VarRef)) {
                    if (isSnapshotLocal(refp->varp())) observed.push_back(refp->varp());
                }
            });
        });
        if (observed.empty()) return;
        std::unordered_map<AstVar*, std::vector<AstAssign*>> stores;
        std::unordered_set<AstVar*> unavailable;
        taskp->foreach([&](AstVarRef* refp) {
            AstVar* const varp = refp->varp();
            if (!refp->access().isWriteOrRW() || !isSnapshotLocal(varp)) return;
            AstNode* parentp = refp->aboveLoopp();
            while (VN_IS(parentp, Sel)) parentp = parentp->aboveLoopp();
            AstAssign* const assignp = VN_CAST(parentp, Assign);
            if (assignp && !assignp->timingControlp() && snapshotDestp(assignp->lhsp()) == refp
                && (VN_IS(assignp->rhsp(), CReset) || assignp->rhsp()->isPure())) {
                stores[varp].push_back(assignp);
            } else {
                unavailable.insert(varp);
            }
        });
        std::unordered_set<AstVar*> visited;
        std::unordered_map<AstVar*, std::vector<AstVar*>> users;
        for (size_t i = 0; i < observed.size(); ++i) {
            AstVar* const varp = observed[i];
            if (!visited.insert(varp).second || unavailable.count(varp)) continue;
            const auto writes = stores.find(varp);
            if (writes == stores.end()) {
                unavailable.insert(varp);
                continue;
            }
            for (AstAssign* const assignp : writes->second) {
                forEachDriveOperand(assignp->rhsp(), [&](AstNodeExpr* operandp) {
                    if (const AstVarRef* const refp = VN_CAST(operandp, VarRef)) {
                        if (isSnapshotLocal(refp->varp())) {
                            users[refp->varp()].push_back(varp);
                            observed.push_back(refp->varp());
                            return;
                        }
                    }
                    if (!VN_IS(operandp, CReset) && !V3Tristate::isDrivenResult(operandp)
                        && !hasSubroutineCaseEnable(operandp))
                        unavailable.insert(varp);
                });
                // Keep the accepted wiring forms in sync with comparisonDriverEnablep.
                if (assignp->rhsp()->exists([](const AstNodeExpr* ep) {
                        return VN_IS(ep, StreamL) || VN_IS(ep, StreamR) || VN_IS(ep, ExprStmt);
                    }))
                    unavailable.insert(varp);
            }
        }
        std::vector<AstVar*> rejected{unavailable.begin(), unavailable.end()};
        for (size_t i = 0; i < rejected.size(); ++i) {
            for (AstVar* const userp : users[rejected[i]]) {
                if (unavailable.insert(userp).second) rejected.push_back(userp);
            }
        }
        taskp->foreach([&](AstVar* varp) {
            if (!visited.count(varp) || unavailable.count(varp)) return;
            FileLine* const fl = varp->fileline();
            AstVar* const maskp = new AstVar{fl, VVarType::BLOCKTEMP, varp->name() + "__VsampleEn",
                                             varp->dtypep()};
            maskp->lifetime(varp->lifetime());
            maskp->funcLocal(true);
            varp->addNextHere(maskp);
            m_snapshotMasks.emplace(varp, maskp);
            for (AstAssign* const assignp : stores.at(varp)) {
                forEachDriveOperand(assignp->rhsp(), [&](AstNodeExpr* ep) {
                    if (const AstVarRef* const rp = VN_CAST(ep, VarRef)) {
                        AstVar* const srcp = rp->varp();
                        if (srcp->isNet() && !srcp->isIO() && !m_aliasMasks.count(srcp)) {
                            m_tgraph.setTristate(srcp);
                        }
                    }
                });
            }
        });
    }

    void visit(AstNodeFTask* nodep) override {
        if (!m_forceEnVars.empty() || !m_aliasMasks.empty()) {
            // Lower forces on resolved nets before task inlining. Collect the original
            // statements first, as lowering inserts a second force or release for the mask.
            std::vector<AstNodeStmt*> stmts;
            nodep->foreach([&](AstNodeStmt* stmtp) {
                if (AstAssignForce* const forcep = VN_CAST(stmtp, AssignForce)) {
                    if (forceEnablep(forcep->lhsp())) stmts.push_back(forcep);
                } else if (AstRelease* const relp = VN_CAST(stmtp, Release)) {
                    if (forceEnablep(relp->lhsp())) stmts.push_back(relp);
                }
            });
            for (AstNodeStmt* const stmtp : stmts) iterate(stmtp);
        }
        if (m_graphing) {
            prepareSnapshots(nodep);
            nodep->foreach([&](AstIf* ifp) { m_booleanConditions.emplace_back(ifp, nodep); });
        }
        // Track stores to module variables before subroutine inlining. Locals and
        // return values belong to the subroutine and do not have a module-level driver.
        VL_RESTORER(m_procedurep);
        m_procedurep = nodep;
        nodep->foreach([&](AstNodeAssign* assignp) {
            if (!VN_IS(assignp, Assign) && !VN_IS(assignp, AssignDly)) return;
            if (!m_graphing) {
                if (AstVarRef* const destp = snapshotDestp(assignp->lhsp())) {
                    const auto mask = m_snapshotMasks.find(destp->varp());
                    if (mask != m_snapshotMasks.end()) {
                        AstNodeExpr* const enp
                            = comparisonDriverEnablep(assignp->rhsp(), DriveUse::SNAPSHOT);
                        UASSERT_OBJ(enp, assignp, "Missing drive mask for a local snapshot");
                        const LhsProjection dest = newLhsProjection(assignp->lhsp(), destp, enp);
                        dest.m_varrefp->varp(mask->second);
                        dest.m_varrefp->name(mask->second->name());
                        FileLine* const fl = assignp->fileline();
                        if (VN_IS(assignp->rhsp(), CReset)) {
                            assignp->addHereThisAsNext(new AstAssign{fl, dest.m_lhsp, enp});
                        } else {
                            // Read both right-hand sides before modifying the stored value or
                            // mask.
                            AstNodeExpr* const lhsp = assignp->lhsp()->unlinkFrBack();
                            AstNodeExpr* const rhsp = assignp->rhsp()->unlinkFrBack();
                            assignp->lhsp(new AstConcat{fl, dest.m_lhsp, lhsp});
                            assignp->rhsp(new AstConcat{fl, enp, rhsp});
                            assignp->dtypeFrom(assignp->rhsp());
                        }
                    }
                }
            }
            if (assignp->lhsp()->exists([&](AstNodeVarRef* refp) {
                    AstVar* const varp = refp->varp();
                    const AstNodeDType* const dtypep = varp->dtypep()->skipRefp();
                    if (!refp->access().isWriteOrRW() || !canHoldZ(varp)) return false;
                    if (isIfaceVariable(varp)) return true;
                    return varp->aboveLoopp() == m_modp && !varp->isNet()
                           && dtypep->isIntegralOrPacked() && !VN_IS(dtypep, NodeUOrStructDType);
                })) {
                iterate(assignp);
            }
        });
        nodep->foreach([&](AstNodeBiop* cmpp) {
            if (!VN_IS(cmpp, EqCase) && !VN_IS(cmpp, NeqCase)) return;
            const AstConst* const constp = VN_CAST(cmpp->lhsp(), Const);
            // The mask can decide the comparison without evaluating its data.
            if (constp && constp->num().hasZ() && cmpp->rhsp()->isPure()
                && hasSubroutineCaseEnable(cmpp->rhsp())) {
                iterate(cmpp);
            }
        });
    }

    void visit(AstCaseItem* nodep) override {
        // don't deal with casez compare '???? values
        iterateAndNextNull(nodep->stmtsp());
    }

    void visit(AstCell* nodep) override {
        VL_RESTORER(m_cellp);
        VL_RESTORER(m_alhs);
        m_cellp = nodep;
        m_alhs = false;
        iterateChildren(nodep);
    }

    // Default: Just iterate
    void visit(AstNode* nodep) override {
        iterateChildren(nodep);
        checkUnhandled(nodep);
    }

    void prepareForceNet(AstVar* varp, bool publicPort) {
        varp->setForcedByCode();
        // A pulled net restores its resolved value after release, even without an assign.
        if (varp->isNet()) varp->isContinuously(true);
        const bool publicVpi
            = v3Global.opt.vpi() && (varp->isSigPublic() || varp->isSigModPublic());
        if (publicVpi) varp->setForceable();
        AstNodeModule* const ownerp = findParentModule(varp);
        const bool child
            = (varp->isInout() || varp->hasCollapsedOutputForce()) && !ownerp->isTop();
        AstVar* enp;
        if (child) {
            enp = new AstVar{varp->fileline(), VVarType::MODULETEMP,
                             varp->name() + "__VforceSenseEn", varp->dtypep()};
            ownerp->addStmtsp(enp);
        } else {
            enp = getCreateEnVarp(varp, varp->isInout() && ownerp->isTop());
        }
        enp->isContinuously(true);
        enp->setForcedByCode();
        m_forceEnVars.emplace(varp, enp);

        if (!publicPort) return;
        // Public ports keep local deposit storage. Only the target of a force is collapsed.
        AstVar* targetp = varp;
        if (child) {
            targetp = new AstVar{varp->fileline(), VVarType::MODULETEMP,
                                 varp->name() + "__VforceTarget", varp->dtypep()};
            ownerp->addStmtsp(targetp);
            if (publicVpi || varp->isSigUserRWPublic()) varp->forceTargetp(targetp);
        }
        targetp->isContinuously(true);
        targetp->setForcedByCode();
        if (v3Global.opt.vpi()) targetp->setForceable();
        m_forceDataVars.emplace(varp, targetp);
    }

    // A force on either side of a collapsed inout acts on both the resolved value and
    // its high-impedance mask. Split ports already carry the child's drive enable upward.
    // Link a separate resolved enable downward, since other instances can drive the bus.
    void linkForceEnables(AstNetlist* netlistp,
                          std::vector<std::pair<AstNodeModule*, AstAlias*>>& aliases) {
        if (!v3Global.hasForceableSignals()) return;
        // A whole output net collapses only at a compatible actual (IEEE 1800-2023 23.3.3.7).
        std::set<AstVar*> outputPorts;
        std::map<AstVar*, std::vector<AstVar*>> neighbors;
        std::vector<AstPin*> pins;
        std::vector<AstPin*> directionalPins;
        netlistp->foreach([&](AstPin* pinp) {
            AstVar* const portp = pinp->modVarp();
            if (!portp || !(portp->isInout() || portp->isPlainOutputNet())) return;
            AstVarRef* const refp = VN_CAST(pinp->exprp(), VarRef);
            AstVar* const actualp = refp ? refp->varp() : nullptr;
            const bool net
                = actualp && (actualp->isNetOrImplicitInout() || actualp->isPlainOutputNet());
            if (!portp->isInout()) {
                outputPorts.insert(portp);
                if (!net || actualp->isWiredNet() || refp->dtypep() != portp->dtypep()) {
                    neighbors[portp];
                    directionalPins.push_back(pinp);
                    return;
                }
            } else if (!net) {
                return;
            }
            neighbors[portp].push_back(actualp);
            neighbors[actualp].push_back(portp);
            pins.push_back(pinp);
        });
        std::vector<AstVar*> work;
        netlistp->foreach([&](AstAssignForce* forcep) {
            AstNodeVarRef* const refp = forceBasep(forcep->lhsp());
            if (!refp) return;
            AstVar* const varp = refp->varp();
            if (!varp->isIO() && varp->isNet() && !varp->isWiredNet()
                && varp->dtypep()->skipRefp()->isIntegralOrPacked() && !m_aliasMasks.count(varp)) {
                // A standalone net has its own resolved drive, even without a collapsed port.
                neighbors[varp];
            }
            // An open input receives a zero drive mask from its parent. Force the
            // local mask alongside the data so forwarding logic sees the driven bits.
            if (m_openInputNets.count(varp)) neighbors[varp];
            if (neighbors.count(varp)) work.push_back(varp);
        });
        if (v3Global.opt.vpi()) {
            for (const auto& entry : neighbors) {
                if (entry.first->isForceable()) work.push_back(entry.first);
            }
        }
        std::set<AstVar*> visited;
        for (AstVar* const seedp : work) {
            if (!visited.insert(seedp).second) continue;
            std::vector<AstVar*> component{seedp};
            bool publicPort = false;
            for (size_t i = 0; i < component.size(); ++i) {
                AstVar* const varp = component[i];
                if (outputPorts.count(varp)) varp->setCollapsedOutputForce();
                if ((varp->isInout() || varp->hasCollapsedOutputForce())
                    && varp->isSigUserRWPublic() && !findParentModule(varp)->isTop()) {
                    publicPort = true;
                }
                for (AstVar* const nextp : neighbors.at(varp)) {
                    if (visited.insert(nextp).second) component.push_back(nextp);
                }
            }
            for (AstVar* const varp : component) prepareForceNet(varp, publicPort);
        }
        for (AstPin* const pinp : directionalPins) {
            AstVar* const portp = pinp->modVarp();
            if (!portp->hasCollapsedOutputForce()) continue;
            AstCell* const cellp = VN_AS(pinp->aboveLoopp(), Cell);
            // Give the child a local net to force, with a one-way assignment to the actual.
            AstVar* netp;
            AstAssignW* assignp = nullptr;
            if (pinp->exprp()) {
                if (const AstVarRef* const refp = VN_CAST(pinp->exprp(), VarRef)) {
                    AstVar* const actualp = refp->varp();
                    if (actualp->isForced() && !m_forceEnVars.count(actualp)) {
                        prepareForceNet(actualp, false);
                    }
                }
                assignp = V3Inst::pinReconnectSimple(pinp, cellp, true, true);
                if (!assignp) continue;  // A diagnosed short removed the connection.
                netp = VN_AS(pinp->exprp(), VarRef)->varp();
                netp->varType(VVarType::WIRE);
            } else {
                const string name = "__VforceOut_" + cellp->name() + "__" + pinp->name();
                netp = new AstVar{pinp->fileline(), VVarType::WIRE, name, portp->dtypep()};
                cellp->addNextHere(netp);
                pinp->exprp(new AstVarRef{pinp->fileline(), netp, VAccess::WRITE});
            }
            prepareForceNet(netp, m_forceDataVars.count(portp));
            if (assignp) {
                std::vector<AstVarRef*> reads;
                assignp->rhsp()->foreach([&](AstVarRef* refp) {
                    if (refp->varp() == netp) reads.push_back(refp);
                });
                for (AstVarRef* const datap : reads) {
                    FileLine* const fl = datap->fileline();
                    VNRelinker relinker;
                    datap->unlinkFrBack(&relinker);
                    relinker.relink(new AstBufIf1{
                        fl, new AstVarRef{fl, m_forceEnVars.at(netp), VAccess::READ}, datap});
                }
            }
            pins.push_back(pinp);
        }
        for (AstPin* const pinp : pins) {
            const auto it = m_forceEnVars.find(pinp->modVarp());
            if (it == m_forceEnVars.end()) continue;
            AstVar* const actualp = VN_AS(pinp->exprp(), VarRef)->varp();
            AstCell* const cellp = VN_AS(pinp->aboveLoopp(), Cell);
            FileLine* const fl = pinp->fileline();
            AstAlias* const aliasp
                = new AstAlias{fl, new AstVarRef{fl, m_forceEnVars.at(actualp), VAccess::WRITE}};
            aliasp->addItemsp(newVarXRef(fl, it->second, cellp->name(), VAccess::READ, ""));
            aliases.emplace_back(findParentModule(cellp), aliasp);
            const auto dataIt = m_forceDataVars.find(pinp->modVarp());
            if (dataIt != m_forceDataVars.end()) {
                AstAlias* const dataAliasp = new AstAlias{
                    fl, newVarXRef(fl, dataIt->second, cellp->name(), VAccess::READ, "")};
                dataAliasp->addItemsp(
                    new AstVarRef{fl, m_forceDataVars.at(actualp), VAccess::WRITE});
                aliases.emplace_back(findParentModule(cellp), dataAliasp);
            }
        }
    }

    static string hierDriverPath(const AstNodeModule* sourcep, const AstVarXRef* refp) {
        // A design top has a unique instance under the synthetic $root wrapper. Here the
        // linked module-relative path also describes top-qualified and absolute references.
        // In a reused module an absolute reference may instead select a different instance.
        if (sourcep && sourcep->level() == 2 && !refp->resolvedDotted().empty()) {
            return refp->resolvedDotted();
        }
        return refp->dotted();
    }

    // A downward path names one descendant for each elaborated instance of fromp.
    // Upward paths can have several writers sharing one destination.
    static std::vector<AstCell*> descendantPath(AstNodeModule* fromp, const string& path,
                                                const AstNodeModule* ownerp) {
        std::vector<AstCell*> cells;
        size_t start = 0;
        while (start < path.size()) {
            AstCell* childp = nullptr;
            for (AstNode* const stmtp : fromp->stmtspList()) {
                if (AstCell* const cellp = VN_CAST(stmtp, Cell)) {
                    // V3Begin flattens generate scopes into the instance name.
                    const string name = VString::replaceSubstr(cellp->name(), "__DOT__", ".");
                    const size_t end = start + name.size();
                    if (path.compare(start, name.size(), name) == 0
                        && (end == path.size() || path[end] == '.')) {
                        childp = cellp;
                        start = end + 1;
                        break;
                    }
                }
            }
            if (!childp) return {};
            cells.push_back(childp);
            fromp = childp->modp();
        }
        if (fromp != ownerp) cells.clear();
        return cells;
    }

    void findOpenInputNets(AstNetlist* netlistp) {
        netlistp->foreach([&](AstPin* pinp) {
            const AstVar* const portp = pinp->modVarp();
            const AstConst* const actualp = VN_CAST(pinp->exprp(), Const);
            if (portp && portp->isInput() && (portp->isNet() || portp->varType() == VVarType::PORT)
                && portp->dtypep()->skipRefp()->isIntegralOrPacked()
                && (portp->dtypep()->isFourstate() || portp->dtypep()->mimicsFourstate())
                && (!pinp->exprp() || (actualp && actualp->num().isAnyZ()))) {
                m_openInputNets.insert(portp);
            }
        });
    }

    // Represent an instance-specific pull as a continuous driver in the target net's
    // resolution. Other bits of a selected net and sibling instances stay undriven.
    void lowerHierPulls(AstNetlist* rootp) {
        std::vector<AstPull*> pulls;
        rootp->foreach([&](AstPull* pullp) { pulls.push_back(pullp); });
        for (AstPull* const pullp : pulls) {
            AstNodeExpr* const exprp = pullp->lhsp();
            AstSel* const selp = VN_CAST(exprp, Sel);
            AstVarXRef* const xrefp = VN_CAST(selp ? selp->fromp() : exprp, VarXRef);
            if (!xrefp || !xrefp->varp() || !xrefp->varp()->isNet()) continue;
            if (selp
                && (!VN_IS(selp->lsbp(), Const) || selp->lsbConst() < 0
                    || selp->msbConst() >= xrefp->width()))
                continue;
            FileLine* const flp = pullp->fileline();
            const int lsb = selp ? selp->lsbConst() : 0;
            V3Number value{pullp, xrefp->width()};
            value.setAllBitsZ();
            for (int i = lsb; i < lsb + exprp->width(); ++i) value.setBit(i, pullp->direction());
            AstAssignW* const assignp
                = new AstAssignW{flp, xrefp->unlinkFrBack(), new AstConst{flp, value}};
            assignp->strengthSpecp(new AstStrengthSpec{flp, VStrength::PULL, VStrength::PULL});
            pullp->replaceWith(new AstAlways{assignp});
            VL_DO_DANGLING(pullp->deleteTree(), pullp);
        }
    }

    // Transfer a continuous hierarchical driver's value and per-bit enable separately.
    // Resolve nets in their own module and preserve the target storage for variables.
    void lowerHierDrivers(AstNetlist* netlistp, std::vector<HierTransfer>& transfers) {
        // A constant part-select can use the regular local-net driver lowering. It
        // produces a per-bit enable, leaving every lane outside the select undriven.
        std::vector<std::pair<AstAssignW*, AstVarXRef*>> drivers;
        netlistp->foreach([&](AstAssignW* assignp) {
            AstNodeExpr* lhsp = assignp->lhsp();
            if (AstSel* const selp = VN_CAST(lhsp, Sel)) {
                if (!VN_IS(selp->lsbp(), Const) || selp->lsbConst() < 0
                    || selp->msbConst() >= selp->fromp()->width())
                    return;
                lhsp = selp->fromp();
            }
            if (AstVarXRef* const xrefp = VN_CAST(lhsp, VarXRef)) {
                drivers.emplace_back(assignp, xrefp);
            }
        });
        if (drivers.empty()) return;
        // Alias operands share storage after scoping. Resolving each operand separately
        // would introduce a tristate driver even for an ordinary drive on a shared bit.
        std::unordered_set<const AstVar*> aliasVars;
        netlistp->foreach([&](AstAlias* aliasp) {
            aliasp->foreach([&](AstVarRef* refp) { aliasVars.insert(refp->varp()); });
        });
        // A downward path from any instance of sourcep has a distinct destination.
        // Equal-strength drivers on different paths can therefore use the same target
        // variables. Multiple drivers on one path must still resolve independently.
        struct Slots final {
            std::map<std::vector<AstCell*>, size_t> nextByPath;
            std::vector<std::pair<AstVar*, AstVar*>> vars;
        };
        std::map<std::tuple<AstNodeModule*, AstVar*, uint8_t, uint8_t>, Slots> slotsByNet;
        unsigned id = 0;
        for (const auto& driver : drivers) {
            AstAssignW* const assignp = driver.first;
            AstVarXRef* const xrefp = driver.second;
            if (aliasVars.count(xrefp->varp())) continue;
            AstVar* const netp = xrefp->varp();
            if (!netp || !netp->dtypep()->skipRefp()->isIntegralOrPacked()) continue;
            // IEEE 1800-2023 6.5: each packed bit of a variable may have a continuous driver.
            const bool variable = netp->varType() == VVarType::VAR && !netp->hasUserInit()
                                  && !netp->isIO()
                                  && xrefp->fileline()->language().systemVerilog();
            if (!netp->isNet() && !variable) { continue; }
            AstNodeModule* const sourcep = findParentModule(assignp);
            AstNodeModule* const ownerp = findParentModule(netp);
            if (!sourcep || !VN_IS(ownerp, Module)) continue;
            const auto path = descendantPath(sourcep, hierDriverPath(sourcep, xrefp), ownerp);
            if (path.empty()) continue;
            FileLine* const fl = assignp->fileline();
            const string prefix = "__VhierDriver" + cvtToStr(id++);
            // In a sibling instance with no driver, the two-state enable defaults to zero.
            AstNodeDType* const bitsp
                = netp->findBitDType(netp->width(), netp->width(), VSigning::UNSIGNED);
            AstVar* const driverp = new AstVar{fl, VVarType::MODULETEMP, prefix, bitsp};
            sourcep->addStmtsp(driverp);
            m_varAux(driverp).hierDriver = true;
            AstVar* const enablep = getCreateEnVarp(driverp, false);
            const auto transfer = [&](AstVar* destp, AstNodeExpr* valuep,
                                      AstVar* sensedVarp = nullptr) {
                AstNodeExpr* destRefp
                    = newVarXRef(fl, destp, xrefp->dotted(), VAccess::WRITE, xrefp->inlinedDots());
                if (variable) {
                    // A selected assignment only updates its own bits of the variable and mask.
                    if (const AstSel* const selp = VN_CAST(assignp->lhsp(), Sel)) {
                        destRefp = new AstSel{fl, destRefp, selp->lsbConst(), selp->widthConst()};
                        valuep = new AstSel{fl, valuep, selp->lsbConst(), selp->widthConst()};
                    }
                }
                transfers.push_back(
                    {sourcep, new AstAlways{new AstAssignW{fl, destRefp, valuep}}, sensedVarp});
            };
            if (variable) {
                // A variable retains its own storage (and single-driver checks). An instance
                // that has no assignment still contains a variable, not a floating net.
                transfer(netp, new AstVarRef{fl, driverp, VAccess::READ});
                if (netp->dtypep()->isFourstate() || netp->dtypep()->mimicsFourstate()) {
                    AstVar*& disabledp = m_hierReads[netp].disabledp;
                    if (!disabledp) {
                        disabledp
                            = new AstVar{fl, VVarType::MODULETEMP, prefix + "__disabled", bitsp};
                        ownerp->addStmtsp(disabledp);
                    }
                    transfer(disabledp, new AstNot{fl, new AstVarRef{fl, enablep, VAccess::READ}},
                             netp);
                }
            } else {
                Slots& slots = slotsByNet[{sourcep, netp, getStrength(assignp, false),
                                           getStrength(assignp, true)}];
                const size_t index = slots.nextByPath[path]++;
                AstStrengthSpec* const strengthp = assignp->strengthSpecp();
                if (index == slots.vars.size()) {
                    AstVar* const inDatap
                        = new AstVar{fl, VVarType::MODULETEMP, prefix + "__data", bitsp};
                    AstVar* const inEnp
                        = new AstVar{fl, VVarType::MODULETEMP, prefix + "__enable", bitsp};
                    ownerp->addStmtsp(inDatap);
                    ownerp->addStmtsp(inEnp);
                    AstAssignW* const drivep
                        = new AstAssignW{fl, new AstVarRef{fl, netp, VAccess::WRITE},
                                         new AstBufIf1{fl, new AstVarRef{fl, inEnp, VAccess::READ},
                                                       new AstVarRef{fl, inDatap, VAccess::READ}}};
                    if (strengthp) drivep->strengthSpecp(strengthp->unlinkFrBack());
                    ownerp->addStmtsp(new AstAlways{drivep});
                    slots.vars.emplace_back(inDatap, inEnp);
                } else if (strengthp) {
                    VL_DO_DANGLING(strengthp->unlinkFrBack()->deleteTree(), strengthp);
                }
                AstVar* const inDatap = slots.vars[index].first;
                AstVar* const inEnp = slots.vars[index].second;
                transfer(inDatap, new AstVarRef{fl, driverp, VAccess::READ});
                transfer(inEnp, new AstVarRef{fl, enablep, VAccess::READ});
            }
            xrefp->replaceWith(new AstVarRef{fl, driverp, VAccess::WRITE});
            VL_DO_DANGLING(xrefp->deleteTree(), xrefp);
        }
    }

    void prepareAliasMasks(AstNetlist* netlistp) {
        std::vector<AstAlias*> aliases;
        netlistp->foreach([&](AstAlias* aliasp) { aliases.push_back(aliasp); });
        if (aliases.empty()) return;
        std::vector<AstVar*> masks;
        for (AstAlias* const aliasp : aliases) {
            AstVar* maskp = nullptr;
            for (AstNodeExpr* const itemp : aliasp->itemspList()) {
                const AstVarRef* const refp = VN_CAST(itemp, VarRef);
                if (!refp || !m_observedDrive.count(refp->varp())) continue;
                AstVar* const varp = refp->varp();
                maskp = new AstVar{aliasp->fileline(), VVarType::WIRE,
                                   varp->name() + "__ValiasDriveMask", varp->dtypep()};
                AstNodeModule* const modp = findParentModule(aliasp);
                modp->addStmtsp(maskp);
                masks.push_back(maskp);
                break;
            }
            if (!maskp) continue;
            for (AstNodeExpr* const itemp : aliasp->itemspList()) {
                if (const AstVarRef* const refp = VN_CAST(itemp, VarRef)) {
                    m_aliasMasks.emplace(refp->varp(), maskp);
                }
            }
        }
        if (m_aliasMasks.empty()) return;
        using Write = std::pair<AstNodeVarRef*, AstNodeExpr*>;
        std::unordered_map<AstVar*, std::vector<Write>> writes;
        // An alias declares shared storage; its operands are not drivers. Mirror the
        // footprint of each actual driver onto the shared mask without changing the data net.
        netlistp->foreach([&](AstNodeVarRef* refp) {
            const auto it = m_aliasMasks.find(refp->varp());
            if (it == m_aliasMasks.end() || !refp->access().isWriteOrRW()
                || VN_IS(refp->aboveLoopp(), Alias))
                return;
            AstNodeExpr* lhsp = refp;
            while (AstSel* const selp = VN_CAST(lhsp->aboveLoopp(), Sel)) {
                if (selp->fromp() != lhsp) break;
                lhsp = selp;
            }
            // The paired force or release updates the mask for its lifetime.
            if (VN_IS(lhsp->aboveLoopp(), AssignForce) || VN_IS(lhsp->aboveLoopp(), Release))
                return;
            writes[it->second].emplace_back(refp, lhsp);
        });
        for (AstVar* const maskp : masks) {
            AstNodeModule* const modp = findParentModule(maskp);
            FileLine* const fl = maskp->fileline();
            V3Number bits{maskp, maskp->width()};
            // A fixed continuous driver contributes its entire part-select for all time.
            // Collect these bits before emitting logic so the constant mask can fold away.
            bool fixed = maskp->dtypep()->skipRefp()->isIntegralOrPacked();
            for (const Write& write : writes[maskp]) {
                AstNodeVarRef* const refp = write.first;
                AstNodeExpr* const lhsp = write.second;
                AstSel* const selp = VN_CAST(lhsp, Sel);
                if (!VN_IS(refp, VarRef) || findParentModule(refp) != modp
                    || !VN_IS(lhsp->aboveLoopp(), AssignW)
                    || (selp && (selp->fromp() != refp || !VN_IS(selp->lsbp(), Const)))) {
                    fixed = false;
                    break;
                }
                const int lsb = selp ? selp->lsbConst() : 0;
                if (lsb < 0 || lsb > maskp->width() - lhsp->width()) {
                    fixed = false;
                    break;
                }
                for (int i = 0; i < lhsp->width(); ++i) bits.setBit(lsb + i, 1);
            }
            if (fixed) {
                modp->addStmtsp(new AstAlways{new AstAssignW{
                    fl, new AstVarRef{fl, maskp, VAccess::WRITE}, new AstConst{fl, bits}}});
                continue;
            }
            modp->addStmtsp(new AstPull{fl, new AstVarRef{fl, maskp, VAccess::WRITE}, false});
            for (const Write& write : writes[maskp]) {
                AstNodeVarRef* const refp = write.first;
                AstNodeExpr* const maskLhsp = write.second->cloneTree(false);
                AstNodeVarRef* const maskRefp = refp->clonep();
                maskRefp->varp(maskp);
                maskRefp->name(maskp->name());
                findParentModule(refp)->addStmtsp(new AstAlways{new AstAssignW{
                    refp->fileline(), maskLhsp, newAllZerosOrOnes(maskLhsp, true)}});
            }
        }
    }

    void connectHierReadEnables() {
        for (const auto& entry : m_hierReads) {
            AstVar* const varp = entry.first;
            const HierRead& read = entry.second;
            if (!read.senseEnp) {
                const auto it = m_senseParents.find(varp);
                if (it != m_senseParents.end()) {
                    for (auto& parent : it->second) pushDeletep(parent.second.actualp);
                }
                continue;
            }
            FileLine* const fl = varp->fileline();
            const auto it = m_senseParents.find(varp);
            if (it != m_senseParents.end()) {
                // The split port's own enable only describes the child's drivers.
                // Read the full resolved mask from the actual at each instance.
                for (const auto& parent : it->second) {
                    AstCell* const cellp = parent.first;
                    for (AstVarRef* const refp : parent.second.refs) {
                        AstVar* const enp = m_hierReads.at(refp->varp()).senseEnp;
                        refp->varp(enp);
                        refp->name(enp->name());
                        refp->access(VAccess::READ);
                    }
                    AstNodeModule* const modp = findParentModule(cellp);
                    AstAssignW* const assignp = new AstAssignW{
                        fl, newVarXRef(fl, read.senseEnp, cellp->name(), VAccess::WRITE, ""),
                        parent.second.actualp};
                    modp->addStmtsp(new AstAlways{assignp});
                    if (varp->declDirection().isOutput()) {
                        TristateStreamReadVisitor::apply(assignp->rhsp(), modp, m_unique, true);
                    }
                }
                continue;
            }
            AstNodeExpr* maskp;
            if (read.disabledp) {
                maskp = new AstNot{fl, new AstVarRef{fl, read.disabledp, VAccess::READ}};
            } else if (!read.driveEnp) {
                // The caller drives a primary input, including the resolved data input of a
                // separately compiled inout. These writes are outside the module's graph.
                // A local output read can request a sense signal after the driver scan.
                // Its complete local write coverage is already recorded on the declaration.
                const bool driven = !varp->isNet() || read.written || m_varAux(varp).fullyWritten
                                    || varp->valuep() || varp->isPrimaryInish()
                                    || varp->isSigUserRWPublic();
                maskp = newAllZerosOrOnes(varp, driven);
            } else {
                maskp = readEnableWithPulls(varp, new AstVarRef{fl, read.driveEnp, VAccess::READ});
            }
            findParentModule(varp)->addStmtsp(new AstAlways{
                new AstAssignW{fl, new AstVarRef{fl, read.senseEnp, VAccess::WRITE}, maskp}});
        }
    }

    void combineIfaceContribs() {
        // After all modules have been processed, combine per-module contributions
        // for each interface tristate signal into final resolution logic.
        // Key is the canonical AstVar in the interface module (shared across instances).
        for (const std::pair<AstVar* const, std::vector<std::pair<AstVar*, AstVar*>>>& kv :
             m_ifaceContribs) {
            AstVar* const invarp = kv.first;
            const std::vector<std::pair<AstVar*, AstVar*>>& contribs = kv.second;
            AstNodeModule* const ifaceModp = findParentModule(invarp);
            UASSERT_OBJ(ifaceModp, invarp, "Interface tristate var has no parent module");
            FileLine* const fl = invarp->fileline();

            UINFO(8, "  IFACE COMBINE " << contribs.size() << " contribs for " << invarp);

            // Build resolution: d = (out0 & en0) | (out1 & en1) | ... | (~combined_en & pull)
            AstNodeExpr* orp = nullptr;
            AstNodeExpr* enp = nullptr;

            for (const std::pair<AstVar*, AstVar*>& contrib : contribs) {
                AstVar* const contribEnp = contrib.first;
                AstVar* const contribOutp = contrib.second;

                AstNodeExpr* const outRefp = new AstVarRef{fl, contribOutp, VAccess::READ};
                AstNodeExpr* const enRefp = new AstVarRef{fl, contribEnp, VAccess::READ};
                AstNodeExpr* const andp = new AstAnd{fl, outRefp, enRefp};

                orp = (!orp) ? andp : new AstOr{fl, orp, andp};

                AstNodeExpr* const enRef2p = new AstVarRef{fl, contribEnp, VAccess::READ};
                enp = (!enp) ? enRef2p : new AstOr{fl, enp, enRef2p};
            }

            // Create or get __en var for this interface signal
            AstVar* envarp = VN_CAST(invarp->user1p(), Var);
            if (!envarp) {
                envarp = new AstVar{fl, VVarType::MODULETEMP, invarp->name() + "__en", invarp};
                envarp->setDfgTriLowered();
                ifaceModp->addStmtsp(envarp);
                invarp->user1p(envarp);
            }

            // Assign combined enable
            AstAssignW* const enAssp
                = new AstAssignW{fl, new AstVarRef{fl, envarp, VAccess::WRITE}, enp};
            UINFOTREE(9, enAssp, "", "iface-enAssp");
            ifaceModp->addStmtsp(new AstAlways{enAssp});

            // A split port receives the resolved net from its parent. Send this
            // instance's combined driver back through the output and enable ports.
            AstVar* const outvarp = m_varAux(invarp).outVarp;
            AstNodeExpr* undrivenp = new AstNot{fl, new AstVarRef{fl, envarp, VAccess::READ}};
            undrivenp = new AstAnd{fl, undrivenp, createPerBitPullConst(invarp)};
            orp = new AstOr{fl, orp, undrivenp};

            AstVarRef* const targetp
                = new AstVarRef{fl, outvarp ? outvarp : invarp, VAccess::WRITE};
            AstAssignW* const assp = new AstAssignW{fl, targetp, orp};
            assp->user2Or(U2_BOTH);
            UINFOTREE(9, assp, "", "iface-lhsp-eqn");
            ifaceModp->addStmtsp(new AstAlways{assp});
        }
    }

    static bool canObserveDrive(const AstVar* varp) {
        return varp && varp->isNet() && !varp->isIO();
    }

    void findObservedDrive(AstNetlist* netlistp) {
        netlistp->foreach([&](AstNodeBiop* cmpp) {
            if (!VN_IS(cmpp, EqCase) && !VN_IS(cmpp, NeqCase)) return;
            forEachCaseComparedNet(cmpp, [&](AstVar* varp) {
                if (canObserveDrive(varp)) m_observedDrive.insert(varp);
            });
        });
        netlistp->foreach([&](AstAssignForce* forcep) {
            // A force owns its target mask and follows the current mask of its source.
            if (const AstNodeVarRef* const refp = forceBasep(forcep->lhsp())) {
                if (canObserveDrive(refp->varp())) m_observedDrive.insert(refp->varp());
            }
            forEachDriveOperand(forcep->rhsp(), [&](AstNodeExpr* operandp) {
                const AstNodeVarRef* const refp = VN_CAST(operandp, NodeVarRef);
                if (refp && canObserveDrive(refp->varp())) m_observedDrive.insert(refp->varp());
            });
        });
        if (m_observedDrive.empty()) return;

        // A whole-net assignment can forward floating bits from a partial driver.
        // Index continuous writers once and follow only wiring expressions upstream.
        std::unordered_map<AstVar*, std::vector<AstNodeExpr*>> writers;
        netlistp->foreach([&](AstAssignW* assignp) {
            forEachDriveOperand(assignp->lhsp(), [&](AstNodeExpr* operandp) {
                const AstNodeVarRef* const refp = VN_CAST(operandp, NodeVarRef);
                if (refp && canObserveDrive(refp->varp())) {
                    writers[refp->varp()].push_back(assignp->rhsp());
                }
            });
        });
        std::vector<AstVar*> work{m_observedDrive.begin(), m_observedDrive.end()};
        for (size_t i = 0; i < work.size(); ++i) {
            const auto writes = writers.find(work[i]);
            if (writes == writers.end()) continue;
            for (AstNodeExpr* const valuep : writes->second) {
                forEachDriveOperand(valuep, [&](AstNodeExpr* operandp) {
                    const AstNodeVarRef* const refp = VN_CAST(operandp, NodeVarRef);
                    if (refp && canObserveDrive(refp->varp())
                        && m_observedDrive.insert(refp->varp()).second) {
                        work.push_back(refp->varp());
                    }
                });
            }
        }
    }

    bool needsDriveCoverage(AstVar* varp) const {
        if (m_observedDrive.count(varp) && !varp->isSigUserRWPublic() && !m_aliasMasks.count(varp))
            return true;
        return varp->isPlainOutputNet() && !varp->valuep() && !varp->isSigUserRWPublic()
               && !varp->isForced();
    }

    static bool isOutputVariable(const AstVar* varp) {
        return varp->declDirection().isOutput()
               && (varp->varType() == VVarType::VAR
                   || (varp->varType().isPort() && varp->isDeclTyped()));
    }

    // A write supplies an expression, a connected child output variable, or an opaque value.
    using DriverValues = std::unordered_map<AstVar*, std::vector<AstNode*>>;

    // Analyze a directly returned expression at this call site. A four-state return
    // type alone does not imply that a driven argument can become high impedance.
    static AstNodeExpr* directReturnp(AstFuncRef* callp) {
        AstNodeFTask* const taskp = callp->taskp();
        if (!taskp || taskp->classMethod() || taskp->dpiImport()) return nullptr;
        AstNodeExpr* resultp = nullptr;
        for (AstNode* const stmtp : taskp->stmtspList()) {
            const AstAssign* const assignp = VN_CAST(stmtp, Assign);
            if (!assignp || resultp) return nullptr;
            const AstVarRef* const lhsp = VN_CAST(assignp->lhsp(), VarRef);
            if (!lhsp || lhsp->varp() != taskp->fvarp()) return nullptr;
            if (!VN_IS(assignp->rhsp(), CReset)) resultp = assignp->rhsp();
        }
        return resultp;
    }

    // Aggregate constructors forward their element values, including the default of a sparse
    // array.
    template <typename T_Func>
    static void forEachInputOperand(AstNodeExpr* exprp, const T_Func& func) {
        forEachDriveOperand(exprp, [&](AstNodeExpr* operandp) {
            if (AstConsArray* const arrayp = VN_CAST(operandp, ConsArray)) {
                if (arrayp->defaultp()) forEachInputOperand(arrayp->defaultp(), func);
                for (AstConsArrayItem* itemp = arrayp->itemsp(); itemp;
                     itemp = VN_AS(itemp->nextp(), ConsArrayItem)) {
                    forEachInputOperand(itemp->valuep(), func);
                }
            } else if (AstConsStruct* const structp = VN_CAST(operandp, ConsStruct)) {
                for (AstConsStructItem* const itemp : structp->itemspList()) {
                    forEachInputOperand(itemp->valuep(), func);
                }
            } else if (AstFuncRef* const callp = VN_CAST(operandp, FuncRef)) {
                AstNodeExpr* const resultp = directReturnp(callp);
                if (!resultp || !canHoldZ(callp)) {
                    func(callp);
                    return;
                }
                const V3TaskConnects ports
                    = V3Task::taskConnects(callp, callp->taskp()->declsp(), nullptr, false);
                forEachDriveOperand(resultp, [&](AstNodeExpr* valuep) {
                    AstVarRef* const refp = VN_CAST(valuep, VarRef);
                    if (refp && refp->varp()->isInput()) {
                        for (const auto& port : ports) {
                            if (port.first != refp->varp()) continue;
                            if (!canHoldZ(port.first)) {
                                func(refp);
                                return;
                            }
                            if (port.second && port.second->exprp()) {
                                forEachInputOperand(port.second->exprp(), func);
                                return;
                            }
                        }
                    }
                    // Calls and other unresolved function-local values remain opaque.
                    func(VN_IS(valuep, Const) || V3Tristate::isDrivenResult(valuep) ? valuep
                                                                                    : callp);
                });
            } else {
                func(operandp);
            }
        });
    }

    void findDrivenSources(const DriverValues& drivers, std::vector<AstVar*>& work) {
        // A module's tristate graph cannot see drivers on the other side of a port or
        // hierarchical reference. Trace just the fan-in of those cross-module reads.
        const size_t numSources = work.size();
        std::unordered_map<AstVar*, size_t> unresolved;
        struct Use final {
            AstVar* varp;
            bool stored;
        };
        std::unordered_map<AstVar*, std::vector<Use>> users;
        std::vector<AstVar*> driven;
        for (size_t i = 0; i < work.size(); ++i) {
            AstVar* const varp = work[i];
            const auto entry = unresolved.emplace(varp, 0);
            if (!entry.second) continue;
            size_t& count = entry.first->second;
            if (varp->isForced() || varp->isSigUserRWPublic() || m_openInputNets.count(varp)
                || (varp->isIO() && !varp->isInput() && !isOutputVariable(varp))
                || (varp->isNet() && !varp->isInput() && !m_varAux(varp).fullyWritten)) {
                ++count;
            }
            const auto addSource = [&](AstVar* sourcep, bool stored) {
                if (!sourcep) {
                    ++count;
                } else if (canHoldZ(sourcep)) {
                    if (!stored) ++count;
                    users[sourcep].push_back({varp, stored});
                    work.push_back(sourcep);
                }
            };
            const auto addValue = [&](AstNodeExpr* exprp) {
                if (!exprp) {
                    ++count;  // External or opaque write
                    return;
                }
                // A procedural variable starts with X (or zero). Its own prior value cannot
                // introduce Z, but a floating source can still be sampled into the variable.
                const AstNode* const parentp = exprp->backp();
                const bool stored = !varp->isNet() && !varp->isIO()
                                    && (VN_IS(parentp, Assign) || VN_IS(parentp, AssignDly));
                forEachInputOperand(exprp, [&](AstNodeExpr* operandp) {
                    if (const AstConst* const cp = VN_CAST(operandp, Const)) {
                        if (cp->num().isAnyZ()) ++count;
                    } else if (const AstNodeVarRef* const refp = VN_CAST(operandp, NodeVarRef)) {
                        addSource(refp->varp(), stored);
                    } else if (!V3Tristate::isDrivenResult(operandp)) {
                        // An opaque four-state expression may supply Z.
                        ++count;
                    }
                });
            };
            if (varp->valuep()) addValue(VN_CAST(varp->valuep(), NodeExpr));
            const auto it = drivers.find(varp);
            if (it != drivers.end()) {
                for (AstNode* const driverp : it->second) {
                    if (AstVar* const portp = VN_CAST(driverp, Var)) {
                        addSource(portp, false);
                    } else {
                        addValue(VN_CAST(driverp, NodeExpr));
                    }
                }
            } else if (varp->isInput() && !varp->isPrimaryIO()) {
                ++count;  // An unconnected input
            }
            if (!count) driven.push_back(varp);
        }
        // A transparent cycle with no proven source can float.
        for (size_t i = 0; i < driven.size(); ++i) {
            AstVar* const varp = driven[i];
            const auto it = users.find(varp);
            if (it != users.end()) {
                for (const Use& use : it->second) {
                    if (!use.stored && --unresolved.at(use.varp) == 0) driven.push_back(use.varp);
                }
            }
        }
        // Propagate possible Z from opaque sources and undriven wiring cycles through both
        // continuous assignments and stored values, including feedback through registers.
        std::vector<AstVar*> floating;
        for (const auto& entry : unresolved) {
            if (entry.second) floating.push_back(entry.first);
        }
        for (size_t i = 0; i < floating.size(); ++i) {
            AstVar* const varp = floating[i];
            // Every writer to the same interface member must contribute a drive mask,
            // including plain writes visited before another instance's floating driver.
            if (VN_IS(findParentModule(varp), Iface)
                && varp->dtypep()->skipRefp()->isIntegralOrPacked()) {
                m_varAux(varp).ifaceTristate = true;
            }
            const auto it = users.find(varp);
            if (it == users.end()) continue;
            for (const Use& use : it->second) {
                size_t& count = unresolved.at(use.varp);
                if (count) continue;
                count = 1;
                floating.push_back(use.varp);
            }
        }
        for (size_t i = 0; i < numSources; ++i) {
            AstVar* const varp = work[i];
            if (!unresolved.at(varp)) m_provenDriven.insert(varp);
        }
    }

    // Map a slice through concatenations and constant selects. nullptr means this use
    // excludes the entire slice. Any other expression ends the transparent wiring path.
    static AstNodeExpr* wiringRangeRootp(AstVarRef* refp, int& low, int& width) {
        AstNodeExpr* exprp = refp;
        while (true) {
            if (AstSel* const selp = VN_CAST(exprp->backp(), Sel)) {
                if (selp->fromp() != exprp || !VN_IS(selp->lsbp(), Const)) return exprp;
                const int lsb = selp->lsbConst();
                if (lsb < 0 || lsb > exprp->width() - selp->widthConst()) return exprp;
                const int start = std::max(low, lsb);
                const int end = std::min(low + width, lsb + selp->widthConst());
                if (start >= end) return nullptr;
                low = start - lsb;
                width = end - start;
                exprp = selp;
            } else if (AstConcat* const catp = VN_CAST(exprp->backp(), Concat)) {
                if (catp->lhsp() == exprp) low += catp->rhsp()->width();
                exprp = catp;
            } else {
                return exprp;
            }
        }
    }

    // If a selected input bit only circulates through ordinary wiring, its enable cannot
    // be observed. Retain the original data path so loop diagnostics name HDL signals.
    void findUnusedInputReads(AstNetlist* netlistp) {
        if (v3Global.opt.trace() || v3Global.opt.vpi() || v3Global.opt.coverage()
            || v3Global.opt.hierarchical() || !v3Global.opt.libCreate().empty()
            || v3Global.opt.allPublic() || v3Global.opt.anyPublicFlat()
            || v3Global.opt.savable()) {
            return;
        }
        using Slice = std::tuple<AstVar*, int, int>;  // Declaration, least-significant bit, width
        std::vector<std::pair<AstVarRef*, Slice>> candidates;
        netlistp->foreach([&](AstAssignW* assp) {
            forEachDriveOperand(assp->rhsp(), [&](AstNodeExpr* operandp) {
                AstVarRef* const refp = VN_CAST(operandp, VarRef);
                if (!refp || !refp->varp()->isInput() || !canHoldZ(refp->varp())
                    || m_provenDriven.count(refp->varp()))
                    return;
                const AstSel* const selp = VN_CAST(refp->backp(), Sel);
                if (selp && selp->fromp() == refp && VN_IS(selp->lsbp(), Const)
                    && selp->lsbConst() >= 0
                    && selp->lsbConst() <= refp->width() - selp->widthConst()) {
                    candidates.emplace_back(
                        refp, Slice{refp->varp(), selp->lsbConst(), selp->widthConst()});
                } else {
                    candidates.emplace_back(refp, Slice{refp->varp(), 0, refp->width()});
                }
            });
        });
        if (candidates.empty()) return;

        std::unordered_map<AstVar*, std::vector<AstNodeVarRef*>> refs;
        std::unordered_map<AstVar*, std::vector<AstPin*>> pins;
        netlistp->foreach([&](AstNodeVarRef* refp) { refs[refp->varp()].push_back(refp); });
        netlistp->foreach([&](AstPin* pinp) {
            if (pinp->modVarp()) pins[pinp->modVarp()].push_back(pinp);
        });
        std::map<Slice, bool> used;
        for (const auto& candidate : candidates) {
            std::vector<Slice> work{candidate.second};
            std::set<Slice> visited;
            bool escapes = false;
            const auto follow = [&](AstNodeExpr* exprp, int low, int width) {
                std::vector<PortSlice> slices;
                if (!exprp || !collectPortSlices(exprp, low, width, 0, slices)) return false;
                for (const PortSlice& slice : slices) {
                    work.emplace_back(slice.netp, slice.netLsb, slice.width);
                }
                return true;
            };
            for (size_t i = 0; i < work.size() && !escapes; ++i) {
                const Slice current = work[i];
                const auto known = used.find(current);
                if (known != used.end()) {
                    escapes = known->second;
                    continue;
                }
                if (!visited.insert(current).second) continue;
                AstVar* const varp = std::get<0>(current);
                if (varp->isPrimaryIO() || varp->isSigPublic() || varp->isForced()
                    || varp->declDirection().isInout() || !VN_IS(findParentModule(varp), Module)) {
                    escapes = true;
                    break;
                }
                if (varp->isIO()) {
                    const auto it = pins.find(varp);
                    if (it == pins.end()) {
                        escapes = true;
                        break;
                    }
                    for (AstPin* const pinp : it->second) {
                        AstNodeExpr* const exprp = VN_CAST(pinp->exprp(), NodeExpr);
                        if (!exprp || exprp->width() != varp->width()
                            || !follow(exprp, std::get<1>(current), std::get<2>(current))) {
                            escapes = true;
                            break;
                        }
                    }
                }
                for (AstNodeVarRef* const usep : refs[varp]) {
                    if (escapes) break;
                    AstVarRef* const refp = VN_CAST(usep, VarRef);
                    if (!refp || refp->access().isRW()) {
                        escapes = true;
                        break;
                    }
                    int low = std::get<1>(current);
                    int width = std::get<2>(current);
                    AstNodeExpr* const exprp = wiringRangeRootp(refp, low, width);
                    if (!exprp) continue;
                    if (AstPin* const pinp = VN_CAST(exprp->backp(), Pin)) {
                        AstVar* const portp = pinp->modVarp();
                        if (portp && pinp->exprp() == exprp && exprp->width() == portp->width()
                            && (portp->declDirection().isInput() || portp->isPlainOutputNet())) {
                            work.emplace_back(portp, low, width);
                            continue;
                        }
                    } else if (AstAssignW* const assp = VN_CAST(exprp->backp(), AssignW)) {
                        if (!assp->strengthSpecp() && !assp->timingControlp()
                            && assp->lhsp()->width() == assp->rhsp()->width()
                            && follow(assp->lhsp() == exprp ? assp->rhsp() : assp->lhsp(), low,
                                      width)) {
                            continue;
                        }
                    }
                    escapes = true;
                }
            }
            for (const Slice& slice : visited) used.emplace(slice, escapes);
            if (!escapes) m_unusedInputReads.insert(candidate.first);
        }
    }

    // A continuous assignment that always supplies data keeps its output slice
    // driven even if another bit on the same net floats or feeds back.
    void findDrivenOutputSlices(AstNetlist* netlistp) {
        if (v3Global.hasAssignDeassign() || v3Global.opt.vpi() || v3Global.opt.allPublic()
            || v3Global.opt.anyPublicFlat())
            return;
        netlistp->foreach([&](AstAssignW* assp) {
            AstSel* const selp = VN_CAST(assp->lhsp(), Sel);
            if (!selp || !VN_IS(selp->lsbp(), Const) || assp->timingControlp()
                || assp->strengthSpecp())
                return;
            const AstVarRef* const refp = VN_CAST(selp->fromp(), VarRef);
            if (!refp || !refp->varp()->isPlainOutputNet() || refp->varp()->isSigUserRWPublic()
                || refp->varp()->isForced() || refp->varp()->hasCollapsedOutputForce()
                || findParentModule(refp->varp())->level() != 2
                || m_varAux(refp->varp()).fullyWritten)
                return;
            const int start = selp->lsbConst();
            if (start < 0 || start > refp->width() - selp->widthConst()) return;
            bool driven = true;
            forEachDriveOperand(assp->rhsp(), [&](AstNodeExpr* operandp) {
                if (const AstConst* const cp = VN_CAST(operandp, Const)) {
                    driven &= !cp->num().isAnyZ();
                } else if (const AstVarRef* const srcp = VN_CAST(operandp, VarRef)) {
                    driven &= !canHoldZ(srcp) || m_provenDriven.count(srcp->varp());
                } else {
                    driven &= V3Tristate::isDrivenResult(operandp);
                }
            });
            if (driven) {
                m_drivenSlices[refp->varp()].emplace_back(start, start + selp->widthConst());
            }
        });
        // Merge adjacent drivers once so reads of wide buses take logarithmic time.
        for (auto& entry : m_drivenSlices) {
            auto& ranges = entry.second;
            std::sort(ranges.begin(), ranges.end());
            size_t n = 0;
            for (const auto& range : ranges) {
                if (n && ranges[n - 1].second >= range.first) {
                    ranges[n - 1].second = std::max(ranges[n - 1].second, range.second);
                } else {
                    ranges[n++] = range;
                }
            }
            ranges.resize(n);
        }
    }

    bool isDrivenSelect(const AstSel* selp) const {
        const AstVarRef* const refp = VN_CAST(selp->fromp(), VarRef);
        if (!refp || !VN_IS(selp->lsbp(), Const)) return false;
        const auto it = m_drivenSlices.find(refp->varp());
        if (it == m_drivenSlices.end()) return false;
        const int start = selp->lsbConst();
        const auto& ranges = it->second;
        const auto range = std::lower_bound(
            ranges.begin(), ranges.end(), start,
            [](const std::pair<int, int>& r, int pos) { return r.second <= pos; });
        return range != ranges.end() && start >= range->first
               && start <= range->second - selp->widthConst();
    }

    static bool isInternalPackedVar(const AstVar* varp) {
        return varp->varType() == VVarType::VAR && !varp->isIO() && !varp->isFuncLocal()
               && varp->dtypep()->skipRefp()->isIntegralOrPacked();
    }
    static bool isIfaceVariable(AstVar* varp) {
        return isInternalPackedVar(varp) && VN_IS(findParentModule(varp), Iface);
    }

    // Collect declarations once. Finding the parent of each written variable walks preceding
    // siblings, making driver discovery quadratic even in a module with no interfaces.
    class IfaceVarVisitor final : public VNVisitor {
        std::unordered_set<AstVar*>& m_vars;  // Internal packed variables declared in interfaces
        void visit(AstNodeModule*) override {}  // Nested classes have their own storage
        void visit(AstVar* nodep) override {
            if (isInternalPackedVar(nodep)) m_vars.insert(nodep);
            iterateChildren(nodep);
        }
        void visit(AstNode* nodep) override { iterateChildren(nodep); }

    public:
        IfaceVarVisitor(AstIface* ifacep, std::unordered_set<AstVar*>& vars)
            : m_vars{vars} {
            iterateChildren(ifacep);
        }
    };

    // Class tasks do not participate in the per-module driver graph. A write through a
    // virtual interface must nevertheless update the selected instance's stored drive mask.
    void prepareVirtualWrites(const std::vector<AstMemberRef*>& virtualWrites) {
        std::vector<std::pair<AstNodeAssign*, AstNodeExpr*>> writes;
        std::unordered_set<AstVar*> floating;
        std::unordered_set<AstVar*> unsupported;
        for (AstMemberRef* const refp : virtualWrites) {
            AstVar* const varp = refp->varp();
            // Match a packed selection on the mask so writes to one lane preserve
            // the drive state of the others. Never evaluate an index twice.
            AstSel* const selp = VN_CAST(refp->backp(), Sel);
            AstNodeExpr* const lhsp = selp ? static_cast<AstNodeExpr*>(selp) : refp;
            AstNodeAssign* const assignp = VN_CAST(lhsp->backp(), NodeAssign);
            if (!(VN_IS(assignp, Assign) || VN_IS(assignp, AssignDly)) || assignp->lhsp() != lhsp
                || !refp->fromp()->isPure()
                || (selp
                    && (selp->fromp() != refp || !VN_IS(selp->lsbp(), Const)
                        || selp->lsbConst() < 0
                        || selp->lsbConst() > refp->width() - selp->widthConst()))) {
                // A plain indexed write still drives the stored value. Avoid
                // installing a floating driver when we cannot copy the LHS.
                if (selp && assignp && assignp->lhsp() == lhsp && m_varAux(varp).ifaceTristate) {
                    m_varAux(varp).virtualWrite = true;
                    getCreateEnVarp(varp, false)->defaultDrivenMask(true);
                }
                unsupported.insert(varp);
                continue;
            }
            AstNodeExpr* const enp
                = comparisonDriverEnablep(assignp->rhsp(), DriveUse::VIRTUAL_WRITE);
            writes.emplace_back(assignp, enp);
            if (enp) floating.insert(varp);
        }
        for (const auto& write : writes) {
            AstNodeAssign* const assignp = write.first;
            AstNodeExpr* const lhsp = assignp->lhsp();
            const AstSel* const selp = VN_CAST(lhsp, Sel);
            AstMemberRef* const refp = VN_AS(selp ? selp->fromp() : lhsp, MemberRef);
            AstVar* const varp = refp->varp();
            // A public member or a separate procedural writer can require a stored
            // mask even when every virtual write supplies a driven value.
            if ((!floating.count(varp) && !m_varAux(varp).ifaceTristate)
                || unsupported.count(varp)) {
                if (write.second) pushDeletep(write.second);
                continue;
            }
            FileLine* const fl = assignp->fileline();
            AstVar* const maskp = getCreateEnVarp(varp, false);
            maskp->varType(VVarType::VAR);
            maskp->sensIfacep(varp->sensIfacep());
            maskp->defaultDrivenMask(true);
            m_varAux(varp).ifaceTristate = true;
            m_varAux(varp).virtualWrite = true;
            m_provenDriven.erase(varp);
            AstMemberRef* const destp
                = new AstMemberRef{fl, refp->fromp()->cloneTreePure(false), maskp};
            destp->access(VAccess::WRITE);
            AstNodeExpr* const valuep = assignp->rhsp()->unlinkFrBack();
            AstNodeExpr* const enp = write.second ? write.second : newAllZerosOrOnes(valuep, true);
            AstNodeExpr* maskLhsp = destp;
            if (selp) maskLhsp = new AstSel{fl, destp, selp->lsbConst(), selp->widthConst()};
            assignp->lhsp(new AstConcat{fl, maskLhsp, lhsp->unlinkFrBack()});
            assignp->rhsp(new AstConcat{fl, enp, valuep});
            assignp->dtypeFrom(assignp->rhsp());
        }
    }

    void findDrivers(AstNetlist* netlistp) {
        DriverValues drivers;
        std::vector<AstVar*> sources;
        std::vector<AstVar*> ifaceReads;
        std::unordered_set<AstVar*> ifaceVars;
        netlistp->foreach([&](AstIface* ifacep) { IfaceVarVisitor{ifacep, ifaceVars}; });
        netlistp->foreach([&](AstPin* pinp) {
            AstVar* const portp = pinp->modVarp();
            if (!portp || !portp->isInput() || !canHoldZ(portp)) return;
            auto& actuals = drivers[portp];
            if (actuals.empty()) sources.push_back(portp);
            actuals.push_back(VN_CAST(pinp->exprp(), NodeExpr));
        });
        netlistp->foreach([&](AstVarXRef* refp) {
            AstVar* const varp = refp->varp();
            if (refp->access().isReadOnly() && varp && ifaceVars.count(varp) && canHoldZ(varp)
                && observesHierDrive(refp)) {
                ifaceReads.push_back(varp);
            }
        });
        // A variable read from another module needs a drive mask only if it can store Z.
        for (const auto& entry : m_hierReads) {
            if (entry.first->varType() == VVarType::VAR) sources.push_back(entry.first);
        }
        // A net's undriven bits float even if their neighbors have drivers. Include local
        // writes in tasks and connections to child output pins.
        std::map<AstVar*, std::vector<std::pair<int, int>>> ranges;
        netlistp->foreach([&](AstNodeVarRef* refp) {
            AstVar* const varp = refp->varp();
            if (!refp->access().isWriteOrRW() || !varp) return;
            const auto it = m_hierReads.find(varp);
            if (it != m_hierReads.end()) it->second.written = true;
            const bool trace = (!sources.empty() || !ifaceReads.empty()) && canHoldZ(varp);
            const bool ifaceVar = ifaceVars.count(varp);
            if (trace || ifaceVar) {
                AstNodeExpr* lhsp = refp;
                while (AstSel* const selp = VN_CAST(lhsp->backp(), Sel)) {
                    if (selp->fromp() != lhsp) break;
                    lhsp = selp;
                }
                const AstNodeAssign* const assignp = VN_CAST(lhsp->backp(), NodeAssign);
                const AstAssignW* const contp = VN_CAST(assignp, AssignW);
                if (ifaceVar && !(VN_IS(assignp, Assign) || VN_IS(assignp, AssignDly))) {
                    m_varAux(varp).nonProceduralWrite = true;
                }
                // Strength/delay and writes without an assignment need their regular resolver.
                AstNode* valuep = nullptr;
                if (assignp && assignp->lhsp() == lhsp
                    && !(contp && (contp->strengthSpecp() || contp->timingControlp()))) {
                    valuep = assignp->rhsp();
                } else if (const AstPin* const pinp = VN_CAST(refp->backp(), Pin)) {
                    AstVar* const portp = pinp->modVarp();
                    if (portp && isOutputVariable(portp) && pinp->exprp() == refp) valuep = portp;
                }
                drivers[varp].push_back(valuep);
            }
            if (!(trace && varp->isNet()) && !needsDriveCoverage(varp)) return;
            // A hierarchical driver may target just one instance of this module.
            if (VN_IS(refp, VarXRef) || m_varAux(varp).fullyWritten) return;
            const AstNodeExpr* exprp = refp;
            int64_t lsb = 0;
            int64_t start = 0;
            int64_t end = varp->width();
            while (const AstSel* const selp = VN_CAST(exprp->backp(), Sel)) {
                if (selp->fromp() != exprp) break;
                // A variable select cannot guarantee a driver for any particular bit.
                if (!VN_IS(selp->lsbp(), Const)) return;
                lsb += selp->lsbConst();
                start = std::max(start, lsb);
                end = std::min(end, lsb + selp->widthConst());
                exprp = selp;
            }
            if (exprp == refp) {
                m_varAux(varp).fullyWritten = true;
            } else if (start < end) {
                ranges[varp].emplace_back(start, end);
            }
        });
        for (auto& it : ranges) {
            if (m_varAux(it.first).fullyWritten) continue;
            std::sort(it.second.begin(), it.second.end());
            int covered = 0;
            for (const auto& range : it.second) {
                if (range.first > covered) break;
                covered = std::max(covered, range.second);
            }
            m_varAux(it.first).fullyWritten = covered == it.first->width();
        }
        // A sibling's continuous assignment may make a virtually written
        // variable float. Trace its drive state before visiting either instance.
        std::vector<AstMemberRef*> virtualWrites;
        netlistp->foreach([&](AstMemberRef* refp) {
            AstVar* const varp = refp->varp();
            if (!refp->access().isWriteOrRW() || !ifaceVars.count(varp) || !canHoldZ(varp)) return;
            const auto* const dtypep = VN_CAST(refp->fromp()->dtypep()->skipRefp(), IfaceRefDType);
            if (!dtypep || !dtypep->isVirtual()) return;
            virtualWrites.push_back(refp);
            m_varAux(varp).hasVirtualWriter = true;
        });
        for (AstVar* const varp : ifaceReads) {
            if (!m_varAux(varp).nonProceduralWrite || m_varAux(varp).hasVirtualWriter) {
                sources.push_back(varp);
            }
        }
        findDrivenSources(drivers, sources);
        prepareVirtualWrites(virtualWrites);
    }

public:
    // CONSTRUCTORS
    TristateVisitor(AstNetlist* netlistp, const std::vector<AstPin*>& liftedPins) {
        m_tgraph.clearAndCheck();
        netlistp->foreach([&](AstAssignW* assignp) { lowerHighzStrength(assignp); });
        prepareArrayElements(netlistp);
        findOpenInputNets(netlistp);
        for (AstPin* const pinp : liftedPins) {
            connectParentSense(pinp->modVarp(), VN_AS(pinp->aboveLoopp(), Cell),
                               VN_AS(pinp->exprp(), VarRef));
        }
        netlistp->foreach([&](AstVarXRef* refp) {
            AstVar* const varp = refp->varp();
            if (refp->access().isReadOnly() && varp && varp->isPlainOutputNet()
                && varp->dtypep()->skipRefp()->isIntegralOrPacked() && observesHierDrive(refp)) {
                // Register the observer before visiting the instances that supply its resolved
                // mask.
                m_hierReads.emplace(varp, HierRead{});
                hierSenseEnablep(varp);
            }
            if (refp->access().isReadOnly() && varp && !varp->isIO()
                && varp->dtypep()->skipRefp()->isIntegralOrPacked()
                && (varp->isNet()
                    || (varp->varType() == VVarType::VAR
                        && (varp->dtypep()->isFourstate() || varp->dtypep()->mimicsFourstate())))
                && VN_IS(findParentModule(varp), Module)) {
                m_hierReads.emplace(varp, HierRead{});
                if (observesHierDrive(refp) && canObserveDrive(varp)) m_observedDrive.insert(varp);
            }
        });
        findObservedDrive(netlistp);
        prepareAliasMasks(netlistp);
        // An undriven output net contributes Z to the parent's resolved wire.
        // The per-module driver graph does not see writes in tasks or across hierarchy.
        findDrivers(netlistp);
        // A hierarchical reader may be processed after the cell that connects this input.
        // Declare the imported enable before visiting cells so every instance supplies its mask.
        netlistp->foreach([&](AstVarXRef* refp) {
            AstVar* const varp = refp->varp();
            if (!refp->access().isReadOnly() || !varp || !varp->declDirection().isInput()
                || varp->isFuncLocal() || !varp->dtypep()->skipRefp()->isIntegralOrPacked()
                || !canHoldZ(varp)) {
                return;
            }
            // A value-only consumer, such as a display, needs no extra port.
            const AstNode* usep = refp->aboveLoopp();
            while (VN_IS(usep, NodeExpr) && !VN_IS(usep, EqCase) && !VN_IS(usep, NeqCase)) {
                usep = usep->aboveLoopp();
            }
            if (VN_IS(usep, Pin) || VN_IS(usep, NodeAssign) || VN_IS(usep, EqCase)
                || VN_IS(usep, NeqCase) || VN_IS(usep, Arg)) {
                getCreateEnVarp(varp, false);
            }
        });
        findDrivenOutputSlices(netlistp);
        findUnusedInputReads(netlistp);
        std::vector<HierTransfer> transfers;
        lowerHierPulls(netlistp);
        lowerHierDrivers(netlistp, transfers);
        std::vector<std::pair<AstNodeModule*, AstAlias*>> aliases;
        linkForceEnables(netlistp, aliases);
        // Process interface modules first, so an interface tristate net is recorded
        // (AuxAstVar::ifaceTristate) before any module that drives it across hierarchy is
        // graphed. A module driving such a net with a plain (non-Z) assign has no Z in its
        // own graph to mark the net tristate, so without this its driver would be dropped.
        // Collect only the interfaces (reverse declaration order to match the pass below).
        std::vector<AstNodeModule*> ifacesp;
        for (AstNode* const modp : netlistp->modulespList()) {
            if (VN_IS(modp, Iface)) ifacesp.push_back(VN_AS(modp, NodeModule));
        }
        for (auto it = ifacesp.rbegin(); it != ifacesp.rend(); ++it) iterate(*it);
        m_processedIfaces = true;
        // Then the rest in the historical order; interfaces are skipped (already done).
        iterateChildrenBackwardsConst(netlistp);

        if (!m_procAssignVars.empty()) {
            netlistp->foreach([&](AstDeassign* deassignp) {
                deassignp->lhsp()->foreach([&](AstNodeVarRef* refp) {
                    if (!refp->access().isWriteOrRW()) return;
                    const auto it = m_procAssignVars.find(refp->varp());
                    if (it == m_procAssignVars.end()) return;
                    // Release both parts while keeping their last assigned values (IEEE 10.6.1).
                    AstNodeExpr* const enRefp = newEnableLhsp(refp, it->second.m_enp);
                    deassignp->addNextHere(new AstDeassign{deassignp->fileline(), enRefp});
                    refp->varp(it->second.m_datap);
                    refp->name(it->second.m_datap->name());
                });
            });
        }

        // Combine interface tristate contributions after all modules processed
        combineIfaceContribs();
        connectHierReadEnables();
        connectArrayElements();
        // These assignments transport already-resolved bits. Keep them outside the tri graph.
        for (const HierTransfer& transfer : transfers) {
            if (transfer.sensedVarp && !m_hierReads.at(transfer.sensedVarp).senseEnp) {
                transfer.stmtp->deleteTree();
            } else {
                transfer.modulep->addStmtsp(transfer.stmtp);
            }
        }
        for (const auto& alias : aliases) alias.first->addStmtsp(alias.second);

        if (!m_outputStorageVars.empty()) {
            // A variable output has no path from the resolved parent net back to its storage.
            // Its data and enable pins already carry the outgoing contribution.
            std::vector<AstPin*> feedback;
            netlistp->foreach([&](AstPin* pinp) {
                if (m_outputStorageVars.count(pinp->modVarp())) feedback.push_back(pinp);
            });
            for (AstPin* pinp : feedback) VL_DO_DANGLING(pinp->unlinkFrBack()->deleteTree(), pinp);
            for (AstVar* const varp : m_outputStorageVars) varp->varType2Out();
        }

#ifdef VL_LEAK_CHECKS
        // It's a bit chaotic up there
        std::vector<AstNode*> unusedRootps;
        netlistp->foreach([&](AstNode* nodep) {
            AstNode* const enp = nodep->user1p();
            if (!enp) return;
            if (enp->backp()) return;
            unusedRootps.emplace_back(enp);
        });
        for (AstNode* const nodep : unusedRootps) VL_DO_DANGLING(nodep->deleteTree(), nodep);
#endif
    }
    ~TristateVisitor() override {
        V3Stats::addStat("Tristate, Tristate resolved nets", m_statTriSigs);
    }
};

//######################################################################
// Recognize a switch control connected to a supply through scalar inout nets.
// Check actual connections for every instance of the switch before folding it.
class TranSupplyControls final {
    using Vars = std::vector<AstVar*>;
    using Connection = std::pair<AstCell*, AstVar*>;  // Instance and its formal port
    std::unordered_map<AstNodeModule*, size_t> m_counts;
    std::unordered_map<AstVar*, Vars> m_parents;
    std::unordered_map<AstVar*, Vars> m_switchNeighbors;
    std::unordered_map<AstVar*, std::vector<Connection>> m_children;
    std::map<Connection, AstVar*> m_actuals;
    std::set<Connection> m_complex;  // Ports with a non-scalar or non-net actual
    std::unordered_set<AstVar*> m_uncertain;  // Nets whose drive strength cannot be proved

    void exclude(AstNode* exprp) {
        if (exprp) exprp->foreach([&](AstNodeVarRef* refp) { m_uncertain.insert(refp->varp()); });
    }
    void recordCell(AstCell* cellp) {
        ++m_counts[cellp->modp()];
        for (AstPin* const pinp : cellp->pinspList()) {
            AstVar* const portp = pinp->modVarp();
            if (!portp || !portp->isWritable() || !pinp->exprp()) continue;
            const Connection edge{cellp, portp};
            const AstVarRef* const refp = VN_CAST(pinp->exprp(), VarRef);
            if (!refp || refp->width() != 1 || portp->width() != 1) {
                // An open terminal has no external drive. Unhandled expressions may
                // connect other nets, so decline a proof that would depend on them.
                const AstConst* const cp = VN_CAST(pinp->exprp(), Const);
                if (!cp || !cp->num().isAllZ()) {
                    m_complex.insert(edge);
                    exclude(pinp->exprp());
                }
                continue;
            }
            AstVar* const actualp = refp->varp();
            m_children[actualp].push_back(edge);
            m_actuals.emplace(edge, actualp);
            if (portp->isInout()) m_parents[portp].push_back(actualp);
        }
    }
    void recordSwitch(AstTran* gatep) {
        if (gatep->offp() && gatep->offp()->isOne()) return;
        const AstVarRef* const a = VN_CAST(gatep->ap(), VarRef);
        const AstVarRef* const b = VN_CAST(gatep->bp(), VarRef);
        if (!a || !b || a->width() != 1 || b->width() != 1) {
            exclude(gatep->ap());
            exclude(gatep->bp());
            return;
        }
        // A variable-controlled switch may close. Include both terminals when
        // searching for contention, regardless of its current state.
        m_switchNeighbors[a->varp()].push_back(b->varp());
        m_switchNeighbors[b->varp()].push_back(a->varp());
    }
    // Trace every instance upwards. An unconnected port or an unsupported
    // expression cannot establish a permanent source for the control.
    bool findSupplies(AstVar* varp, Vars& rails) const {
        Vars pending{varp};
        std::unordered_set<AstVar*> seen;
        for (size_t i = 0; i < pending.size(); ++i) {
            AstVar* const vp = pending[i];
            if (!seen.insert(vp).second) continue;
            if (vp->varType() == VVarType::SUPPLY0 || vp->varType() == VVarType::SUPPLY1) {
                rails.push_back(vp);
                continue;
            }
            const auto it = m_parents.find(vp);
            if (!vp->isInout() || it == m_parents.end()) return false;
            AstNodeModule* const ownerp = findParentModule(vp);
            const auto count = m_counts.find(ownerp);
            if (count == m_counts.end() || it->second.size() != count->second) return false;
            pending.insert(pending.end(), it->second.begin(), it->second.end());
        }
        return !rails.empty();
    }
    // Traverse actual instance connections from a known supply. A reused
    // primitive can conduct ground in one instance and power in another.
    bool uncontended(AstVar* railp) const {
        using ScopedVar = std::pair<size_t, AstVar*>;
        using Scope = std::pair<size_t, AstCell*>;
        const VVarType opposite
            = railp->varType() == VVarType::SUPPLY0 ? VVarType::SUPPLY1 : VVarType::SUPPLY0;
        std::vector<Scope> scopes{{0, nullptr}};
        std::map<Scope, size_t> scopeIds;
        std::vector<ScopedVar> pending{{0, railp}};
        std::set<ScopedVar> seen;
        for (size_t i = 0; i < pending.size(); ++i) {
            const ScopedVar node = pending[i];
            if (!seen.insert(node).second) continue;
            const size_t scope = node.first;
            AstVar* const vp = node.second;
            if (m_uncertain.count(vp) || vp->varType() == opposite || vp->varType().isWiredNet()
                || vp->isForced() || vp->isSigUserRWPublic() || vp->isPrimaryIO())
                return false;
            if (vp->isWritable()) {
                if (!scope) return false;  // The enclosing design may contribute a driver.
                const Connection edge{scopes[scope].second, vp};
                if (m_complex.count(edge)) return false;
                const auto it = m_actuals.find(edge);
                if (it != m_actuals.end()) pending.emplace_back(scopes[scope].first, it->second);
            }
            const auto neighbors = m_switchNeighbors.find(vp);
            if (neighbors != m_switchNeighbors.end()) {
                for (AstVar* const v : neighbors->second) pending.emplace_back(scope, v);
            }
            const auto children = m_children.find(vp);
            if (children == m_children.end()) continue;
            for (const Connection& edge : children->second) {
                const Scope key{scope, edge.first};
                const auto entry = scopeIds.emplace(key, scopes.size());
                if (entry.second) scopes.push_back(key);
                pending.emplace_back(entry.first->second, edge.second);
            }
        }
        return true;
    }

public:
    explicit TranSupplyControls(AstNetlist* rootp) {
        std::vector<std::pair<AstTran*, AstVar*>> gates;
        rootp->foreach([&](AstTran* gp) {
            if (const AstVarRef* const refp = VN_CAST(gp->offp(), VarRef)) {
                if (refp->width() == 1) gates.emplace_back(gp, refp->varp());
            }
        });
        if (gates.empty()) return;
        rootp->foreach([&](AstCell* cellp) { recordCell(cellp); });
        rootp->foreach([&](AstTran* gp) { recordSwitch(gp); });
        rootp->foreach([&](AstAlias* ap) { exclude(ap); });
        rootp->foreach([&](AstAssignW* ap) {
            AstStrengthSpec* const sp = ap->strengthSpecp();
            if (!sp
                || (sp->strength0() != VStrength::SUPPLY && sp->strength1() != VStrength::SUPPLY))
                return;
            const AstVarRef* const refp = VN_CAST(ap->lhsp(), VarRef);
            if (refp
                && ((refp->varp()->varType() == VVarType::SUPPLY0 && ap->rhsp()->isZero())
                    || (refp->varp()->varType() == VVarType::SUPPLY1 && ap->rhsp()->isOne())))
                return;
            exclude(ap->lhsp());
        });
        std::unordered_map<AstVar*, bool> checked;
        for (const auto& gate : gates) {
            Vars rails;
            if (!findSupplies(gate.second, rails)) continue;
            const VVarType type = rails.front()->varType();
            const bool safe = std::all_of(rails.begin(), rails.end(), [&](AstVar* railp) {
                if (railp->varType() != type) return false;
                const auto inserted = checked.emplace(railp, false);
                if (inserted.second) inserted.first->second = uncontended(railp);
                return inserted.first->second;
            });
            if (safe) {
                AstNodeExpr* const oldp = gate.first->offp();
                oldp->replaceWith(new AstConst{oldp->fileline(), AstConst::BitTrue{},
                                               type == VVarType::SUPPLY1});
                VL_DO_DANGLING(oldp->deleteTree(), oldp);
            }
        }
    }
};

// IEEE 1800-2023 28.13: a tran passes a supply as strong. A plain wire port
// connection retains the supply. Keep the two local supply contributions beside
// the common switch network; connect them across ports, never across switches.
class TranSupplyStrength final {
    struct Sense final {
        AstVar* m_readp;
        AstVar* m_supplyp;  // Net carrying the local supply-strength contributions
    };
    using Links = std::unordered_map<AstVar*, std::vector<AstVar*>>;
    std::unordered_map<AstVar*, Sense> m_senses;

    static bool scalarNet(AstVar* varp) {
        if (!varp || varp->width() != 1 || !varp->varType().isPlainNet()) return false;
        // A typed output without a net kind is a variable (23.2.2.3).
        return !varp->declDirection().isOutput() || varp->isPlainOutputNet();
    }
    static AstVar* scalar(AstNode* exprp) {
        const auto* const refp = VN_CAST(exprp, VarRef);
        return refp && scalarNet(refp->varp()) ? refp->varp() : nullptr;
    }
    static AstConst* bit(FileLine* fl, bool value) {
        return value ? new AstConst{fl, AstConst::BitTrue{}}
                     : new AstConst{fl, AstConst::BitFalse{}};
    }
    static AstConst* floating(FileLine* fl, int width = 1, int drivenBit = -1) {
        V3Number z{fl, width, 0};
        z.setAllBitsZ();
        if (drivenBit >= 0) z.setBit(drivenBit, 1);
        return new AstConst{fl, z};
    }
    static AstVarRef* read(AstVar* varp) {
        return new AstVarRef{varp->fileline(), varp, VAccess::READ};
    }
    static AstNodeExpr* forward(AstVar* varp) {
        FileLine* const fl = varp->fileline();
        return new AstCond{fl, new AstNeqCase{fl, floating(fl), read(varp)}, read(varp),
                           floating(fl)};
    }
    static AstNodeExpr* driveLevel(AstVar* varp, bool one) {
        FileLine* const fl = varp->fileline();
        AstNodeExpr* const enabledp
            = new AstAnd{fl, new AstNeqCase{fl, floating(fl), read(varp)},
                         one ? static_cast<AstNodeExpr*>(read(varp)) : new AstNot{fl, read(varp)}};
        return new AstCond{fl, enabledp, bit(fl, one), floating(fl)};
    }
    static AstAssignW* drive(AstNodeModule* modp, AstVar* varp, AstNodeExpr* rhsp,
                             AstNode* delayp = nullptr) {
        FileLine* const fl = varp->fileline();
        AstAssignW* const assignp
            = new AstAssignW{fl, new AstVarRef{fl, varp, VAccess::WRITE}, rhsp, delayp};
        modp->addStmtsp(new AstAlways{assignp});
        return assignp;
    }
    static AstVar* net(AstNodeModule* modp, AstVar* varp, const string& name, bool flags,
                       bool port = false) {
        AstVar* const outp = new AstVar{varp->fileline(), VVarType::WIRE, name, VFlagLogicPacked{},
                                        flags ? 2 : 1};
        if (port) {
            outp->direction(VDirection::INOUT);
            outp->declDirection(VDirection::INOUT);
        }
        modp->addStmtsp(outp);
        return outp;
    }
    static void connect(AstPin* pinp, AstVar* formalp, AstVar* actualp) {
        FileLine* const fl = pinp->fileline();
        auto* const freshp
            = new AstPin{fl, 0, formalp->name(), new AstVarRef{fl, actualp, VAccess::WRITE}};
        freshp->modVarp(formalp);
        pinp->addNextHere(freshp);
    }

public:
    explicit TranSupplyStrength(AstNetlist* rootp) {
        std::vector<AstAssignW*> drivers;
        rootp->foreach([&](AstAssignW* assignp) {
            AstStrengthSpec* const strengthp = assignp->strengthSpecp();
            if (strengthp
                && (strengthp->strength0() == VStrength::SUPPLY
                    || strengthp->strength1() == VStrength::SUPPLY)
                && scalar(assignp->lhsp()))
                drivers.push_back(assignp);
        });
        if (drivers.empty()) return;
        // A supply can reach a switch terminal without attenuation only via ordinary
        // connections. Follow whole wire-to-wire ports (23.3.3.7), keeping opposite
        // sides of switches separate. Expressions and variable ports assign values.
        Links links;
        std::unordered_set<AstVar*> switchEnds;
        rootp->foreach([&](AstTran* gatep) {
            if (gatep->offp() && !gatep->offp()->isZero()) return;
            AstVar* const leftp = scalar(gatep->ap());
            AstVar* const rightp = scalar(gatep->bp());
            if (leftp == rightp) return;
            if (leftp) switchEnds.insert(leftp);
            if (rightp) switchEnds.insert(rightp);
        });
        if (switchEnds.empty()) return;
        std::vector<std::pair<AstPin*, AstVar*>> pins;
        rootp->foreach([&](AstPin* pinp) {
            AstVar* const formalp = pinp->modVarp();
            AstVar* const actualp = scalar(pinp->exprp());
            // Input-only pins sample the resolved local value. Drive-capable
            // input nets have already been coerced to inout by V3LinkLValue.
            if (scalarNet(formalp) && (formalp->isInout() || formalp->direction().isOutput())
                && actualp) {
                pins.emplace_back(pinp, actualp);
                links[formalp].push_back(actualp);
                links[actualp].push_back(formalp);
            }
        });
        std::unordered_set<AstVar*> seen;
        std::vector<AstVar*> terminals;
        // Definition-level reachability may include several instances. Generated
        // nets are instance-local, and each pin connects only its actual instance.
        for (AstAssignW* const assignp : drivers) {
            AstVar* const sourcep = scalar(assignp->lhsp());
            if (!seen.insert(sourcep).second) continue;
            std::vector<AstVar*> component{sourcep};
            bool switched = false;
            for (size_t i = 0; i < component.size(); ++i) {
                AstVar* const varp = component[i];
                switched |= switchEnds.count(varp) != 0;
                for (AstVar* const nextp : links[varp]) {
                    if (seen.insert(nextp).second) component.push_back(nextp);
                }
            }
            if (switched) terminals.insert(terminals.end(), component.begin(), component.end());
        }
        if (terminals.empty()) return;
        for (AstVar* const varp : terminals) {
            AstNodeModule* const modp = findParentModule(varp);
            const bool port = varp->direction().isAny() && !modp->isTop();
            m_senses.emplace(varp,
                             Sense{net(modp, varp, varp->name() + "__VtranLocal", false),
                                   net(modp, varp, varp->name() + "__VtranSupply", true, port)});
        }
        rootp->foreach([&](AstNodeVarRef* refp) {
            if (!refp->access().isReadOnly()) return;
            const auto it = m_senses.find(refp->varp());
            if (it == m_senses.end()) return;
            refp->varp(it->second.m_readp);
            if (VN_IS(refp, VarXRef)) refp->name(it->second.m_readp->name());
            if (AstAssignW* const assignp = VN_CAST(refp->backp(), AssignW)) {
                if (assignp->rhsp() == refp && VN_IS(refp, VarRef)) {
                    // An output forwarding this sense must also forward its floating state.
                    refp->replaceWith(forward(it->second.m_readp));
                    VL_DO_DANGLING(refp->deleteTree(), refp);
                }
            }
        });
        for (const auto& pin : pins) {
            AstPin* const pinp = pin.first;
            const auto formalIt = m_senses.find(pinp->modVarp());
            if (formalIt == m_senses.end()) continue;
            const Sense& actual = m_senses.at(pin.second);
            connect(pinp, formalIt->second.m_supplyp, actual.m_supplyp);
        }
        unsigned id = 0;
        for (AstAssignW* const assignp : drivers) {
            AstVar* const varp = scalar(assignp->lhsp());
            const auto it = m_senses.find(varp);
            if (it == m_senses.end()) continue;
            FileLine* const fl = assignp->fileline();
            AstNodeModule* const modp = findParentModule(assignp);
            AstVar* const driverp = net(modp, varp, "__VtranDrive" + cvtToStr(id++), false);
            // Evaluate the source and its continuous-assignment delay only once.
            AstNode* const delayp = assignp->timingControlp();
            drive(modp, driverp, assignp->rhsp()->unlinkFrBack(),
                  delayp ? delayp->unlinkFrBack() : nullptr);
            AstStrengthSpec* const strengthp = assignp->strengthSpecp()->unlinkFrBack();
            const bool supplyZero = strengthp->strength0() == VStrength::SUPPLY;
            const bool supplyOne = strengthp->strength1() == VStrength::SUPPLY;
            const VStrength low
                = supplyZero ? VStrength{VStrength::STRONG} : strengthp->strength0();
            const VStrength high
                = supplyOne ? VStrength{VStrength::STRONG} : strengthp->strength1();
            if (low == high) {
                assignp->rhsp(forward(driverp));
                assignp->strengthSpecp(new AstStrengthSpec{fl, low, high});
            } else {
                // Use a uniform-strength driver for each enabled level; the normal
                // resolver can combine these with competing strengths at other terminals.
                const bool driveOne = low == VStrength::HIGHZ;
                const VStrength primary = driveOne ? high : low;
                assignp->rhsp(driveLevel(driverp, driveOne));
                assignp->strengthSpecp(new AstStrengthSpec{fl, primary, primary});
                if (!driveOne && high != VStrength::HIGHZ) {
                    AstAssignW* const secondp = drive(modp, varp, driveLevel(driverp, true));
                    secondp->strengthSpecp(new AstStrengthSpec{fl, high, high});
                }
            }
            drive(modp, it->second.m_supplyp,
                  new AstCond{fl, new AstNeqCase{fl, floating(fl), read(driverp)},
                              new AstCond{fl, read(driverp), floating(fl, 2, supplyOne ? 1 : -1),
                                          floating(fl, 2, supplyZero ? 0 : -1)},
                              floating(fl, 2)});
            VL_DO_DANGLING(strengthp->deleteTree(), strengthp);
        }
        for (AstVar* const varp : terminals) {
            const Sense& sense = m_senses.at(varp);
            AstNodeModule* const modp = findParentModule(varp);
            FileLine* const fl = varp->fileline();
            AstAssignW* const biasp
                = drive(modp, sense.m_supplyp, new AstConst{fl, V3Number{fl, 2, 0}});
            biasp->strengthSpecp(new AstStrengthSpec{fl, VStrength::PULL, VStrength::PULL});
            drive(modp, sense.m_readp, forward(varp));
            // Keep each polarity as a separate drive so equal-strength conflicts
            // use the ordinary net resolver.
            for (int level = 0; level < 2; ++level) {
                AstAssignW* const supplyp
                    = drive(modp, sense.m_readp,
                            new AstCond{fl, new AstSel{fl, read(sense.m_supplyp), level, 1},
                                        bit(fl, level != 0), floating(fl)});
                supplyp->strengthSpecp(
                    new AstStrengthSpec{fl, VStrength::SUPPLY, VStrength::SUPPLY});
            }
        }
    }
};

// Fold unconditional scalar switches into a single resolved net. When a switch
// connects two formal ports, carry that connection into each instance's actual
// nets. Feeding one resolved value back as a driver would prevent release.
class TranNets final {
    // Offsets are normalized packed bit offsets after width checking.
    using Bit = std::pair<AstVar*, int>;
    using Ports = std::vector<std::pair<Bit, Bit>>;
    using Aliases = std::map<Bit, Bit>;
    std::unordered_map<AstNodeModule*, Ports> m_ports;
    Aliases m_representative;  // Parent of each merged bit in the current module
    Aliases m_hierAliases;  // Final representatives used to rewrite hierarchical references
    std::vector<Bit> m_order;  // Merged bits in connection order

    Bit representative(Bit bit) const {
        while (true) {
            const auto it = m_representative.find(bit);
            if (it == m_representative.end()) return bit;
            bit = it->second;
        }
    }
    static Bit terminal(AstNodeExpr* exprp, int index) {
        if (!exprp || index < 0 || index >= exprp->width()) return {};
        if (AstSel* const selp = VN_CAST(exprp, Sel)) {
            if (!VN_IS(selp->lsbp(), Const)) return {};
            return terminal(selp->fromp(), index + selp->lsbConst());
        }
        if (AstConcat* const catp = VN_CAST(exprp, Concat)) {
            const int split = catp->rhsp()->width();
            return index < split ? terminal(catp->rhsp(), index)
                                 : terminal(catp->lhsp(), index - split);
        }
        const AstVarRef* const refp = VN_CAST(exprp, VarRef);
        if (!refp) return {};
        AstVar* const varp = refp->varp();
        const VVarType type = varp->varType();
        if (type.isPlainNet()) { return {varp, index}; }
        return {};
    }
    void connect(AstNode* nodep, Bit left, Bit right) {
        if (!left.first || !right.first) {
            nodep->v3warn(E_UNSUPPORTED,
                          "Unsupported: tran connection requires statically selected wire nets");
            return;
        }
        left = representative(left);
        right = representative(right);
        if (left == right) return;
        if ((!left.first->isIO() && right.first->isIO())
            || (left.first->isIO() == right.first->isIO()
                && std::make_pair(left.first->name(), left.second)
                       > std::make_pair(right.first->name(), right.second))) {
            std::swap(left, right);
        }
        m_representative.emplace(right, left);
        m_order.push_back(right);
    }
    static AstNodeExpr* sliceRef(AstNodeVarRef* refp, Bit bit, int width) {
        AstNodeVarRef* const newp = refp->cloneTree(false);
        newp->varp(bit.first);
        if (AstVarXRef* const xrefp = VN_CAST(newp, VarXRef)) xrefp->name(bit.first->name());
        if (bit.second == 0 && width == bit.first->width()) return newp;
        return new AstSel{refp->fileline(), newp, bit.second, width};
    }
    static void rewriteRef(AstNodeVarRef* refp, const Aliases& aliases) {
        AstVar* const varp = refp->varp();
        if (!varp) return;
        const auto first = aliases.lower_bound({varp, 0});
        if (first == aliases.end() || first->first.first != varp) return;
        AstNodeExpr* oldp = refp;
        int start = 0;
        int end = varp->width();
        if (AstSel* const selp = VN_CAST(refp->backp(), Sel)) {
            if (selp->fromp() == refp && VN_IS(selp->lsbp(), Const) && selp->lsbConst() >= 0
                && selp->msbConst() < end) {
                oldp = selp;
                start = selp->lsbConst();
                end = start + selp->widthConst();
            }
        }
        auto lookup = [&](int index) {
            const Bit bit{varp, index};
            const auto it = aliases.find(bit);
            return it == aliases.end() ? bit : it->second;
        };
        // Keep adjacent bits of the same net as one select on reads and writes.
        AstNodeExpr* resultp = nullptr;
        for (int index = start; index < end;) {
            const Bit bit = lookup(index);
            int width = 1;
            while (index + width < end
                   && lookup(index + width) == Bit{bit.first, bit.second + width})
                ++width;
            AstNodeExpr* const slicep = sliceRef(refp, bit, width);
            resultp = resultp ? new AstConcat{refp->fileline(), slicep, resultp} : slicep;
            index += width;
        }
        resultp->dtypeFrom(oldp);
        oldp->replaceWith(resultp);
        VL_DO_DANGLING(oldp->deleteTree(), oldp);
    }
    void collapse(AstNodeModule* modp) {
        std::vector<AstTran*> gates;
        modp->foreach([&](AstTran* gatep) {
            if (!gatep->offp() || gatep->offp()->isZero()) {
                connect(gatep, terminal(gatep->ap(), 0), terminal(gatep->bp(), 0));
            } else if (!gatep->offp()->isOne()) {
                gatep->v3warn(E_UNSUPPORTED, "Unsupported: tranif0 with a variable control");
            }
            gates.push_back(gatep);
        });
        for (AstTran* gatep : gates) VL_DO_DANGLING(gatep->unlinkFrBack()->deleteTree(), gatep);
        modp->foreach([&](AstCell* cellp) {
            const auto it = m_ports.find(cellp->modp());
            if (it == m_ports.end()) return;
            std::unordered_map<AstVar*, AstPin*> pins;
            for (AstPin* const pinp : cellp->pinspList()) pins.emplace(pinp->modVarp(), pinp);
            const auto actual = [&](AstVar* formalp) -> AstNodeExpr* {
                AstPin*& pinp = pins[formalp];
                if (!pinp) {
                    pinp = new AstPin{cellp->fileline(), formalp->pinNum(), formalp->name(),
                                      nullptr};
                    pinp->modVarp(formalp);
                    cellp->addPinsp(pinp);
                }
                if (!pinp->exprp()) {
                    // An open switch terminal still participates in the child circuit. Give
                    // each instance its own floating net for drivers returning through it.
                    FileLine* const flp = pinp->fileline();
                    AstVar* const wirep
                        = new AstVar{flp, VVarType::WIRE,
                                     "__VtranOpen__" + cellp->name() + "__" + formalp->name(),
                                     formalp->dtypep()};
                    cellp->addNextHere(wirep);
                    pinp->exprp(new AstVarRef{flp, wirep, VAccess::WRITE});
                }
                return VN_CAST(pinp->exprp(), NodeExpr);
            };
            for (const auto& pair : it->second) {
                AstNodeExpr* const leftp = actual(pair.first.first);
                AstNodeExpr* const rightp = actual(pair.second.first);
                connect(cellp, terminal(leftp, pair.first.second),
                        terminal(rightp, pair.second.second));
            }
        });
        if (m_order.empty()) return;
        Aliases aliases;
        std::unordered_set<AstVar*> affected;
        for (const Bit& bit : m_order) {
            aliases.emplace(bit, representative(bit));
            affected.insert(bit.first);
        }
        // Work on a snapshot so replacement references are not rewritten again.
        std::vector<AstVarRef*> refs;
        modp->foreach([&](AstVarRef* refp) {
            if (affected.count(refp->varp())) refs.push_back(refp);
        });
        for (AstVarRef* refp : refs) rewriteRef(refp, aliases);
        for (const Bit& bit : m_order) {
            const Bit target = aliases.at(bit);
            m_hierAliases.emplace(bit, target);
            AstVar* const aliasp = bit.first;
            if (aliasp->isIO()) {
                if (modp->isTop()) {
                    aliasp->v3warn(E_UNSUPPORTED,
                                   "Unsupported: tran between external model ports");
                }
                m_ports[modp].emplace_back(bit, target);
            } else {
                FileLine* const fl = aliasp->fileline();
                auto makeBit = [&](Bit which, VAccess access) -> AstNodeExpr* {
                    AstNodeExpr* const refp = new AstVarRef{fl, which.first, access};
                    if (which.first->width() == 1) return refp;
                    return new AstSel{fl, refp, which.second, 1};
                };
                modp->addStmtsp(new AstAlways{new AstAssignW{fl, makeBit(bit, VAccess::WRITE),
                                                             makeBit(target, VAccess::READ)}});
            }
        }
        m_representative.clear();
        m_order.clear();
    }

public:
    explicit TranNets(AstNetlist* rootp) {
        if (!rootp->exists([](const AstTran*) { return true; })) return;
        TranSupplyStrength{rootp};
        std::vector<AstNodeModule*> modules;
        for (AstNodeModule* const modp : rootp->modulespList()) modules.push_back(modp);
        for (auto it = modules.rbegin(); it != modules.rend(); ++it) collapse(*it);
        std::vector<AstVarXRef*> refs;
        rootp->foreach([&](AstVarXRef* refp) {
            const auto it = m_hierAliases.lower_bound({refp->varp(), 0});
            if (it != m_hierAliases.end() && it->first.first == refp->varp()) refs.push_back(refp);
        });
        for (AstVarXRef* refp : refs) rewriteRef(refp, m_hierAliases);
    }
};

// Tristate class functions

// A two-state value is always driven. These four-state operators can produce
// X when an operand floats, but cannot propagate Z to their result.
bool V3Tristate::isDrivenResult(const AstNodeExpr* exprp) {
    const AstNodeDType* const typep = exprp->dtypep()->skipRefp();
    return (!typep->isFourstate() && !typep->mimicsFourstate()) || VN_IS(exprp, NodeBiCom)
           || VN_IS(exprp, Sub) || VN_IS(exprp, Div) || VN_IS(exprp, DivS) || VN_IS(exprp, ModDiv)
           || VN_IS(exprp, ModDivS) || VN_IS(exprp, Negate) || VN_IS(exprp, Not)
           || VN_IS(exprp, LogNot) || VN_IS(exprp, LogAnd) || VN_IS(exprp, LogOr)
           || VN_IS(exprp, RedAnd) || VN_IS(exprp, RedOr) || VN_IS(exprp, RedXor)
           || VN_IS(exprp, Lt) || VN_IS(exprp, LtS) || VN_IS(exprp, Lte) || VN_IS(exprp, LteS)
           || VN_IS(exprp, Gt) || VN_IS(exprp, GtS) || VN_IS(exprp, Gte) || VN_IS(exprp, GteS);
}

void V3Tristate::tristateAll(AstNetlist* nodep) {
    UINFO(2, __FUNCTION__ << ":");
    { TranSupplyControls{nodep}; }
    { TranNets{nodep}; }
    const auto liftedPins = V3Inst::liftHierInoutPins(nodep);
    { TristateVisitor{nodep, liftedPins}; }  // Destruct before checking
    V3Global::dumpCheckGlobalTree("tristate", 0, dumpTreeEitherLevel() >= 3);
}
