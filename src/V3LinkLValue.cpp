// -*- mode: C++; c-file-style: "cc-mode" -*-
//*************************************************************************
// DESCRIPTION: Verilator: LValue module/signal name references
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
// LinkLValue TRANSFORMATIONS:
//      Top-down traversal
//          Set lvalue() attributes on appropriate VARREFs.
//*************************************************************************

#include "V3PchAstNoMT.h"  // VL_MT_DISABLED_CODE_UNIT

#include "V3LinkLValue.h"

#include "V3Const.h"
#include "V3Task.h"

VL_DEFINE_DEBUG_FUNCTIONS;

//######################################################################
// Link state, as a visitor of each AstNode

class LinkLValueVisitor final : public VNVisitor {
    // NODE STATE

    // STATE - for current visit position (use VL_RESTORER)
    bool m_setContinuously = false;  // Set that var has some continuous assignment
    bool m_setForcedByCode = false;  // Set that var is the target of an AstAssignForce/AstRelease
    bool m_setIfRand = false;  // Update VarRefs if var declared as rand
    bool m_setStrengthSpecified = false;  // Set that var has assignment with strength specified.
    bool m_inFunc = false;  // Set if inside AstNodeFTask
    bool m_inInitialStatic = false;  // Set if inside AstInitialStatic
    bool m_inInitialStaticStmt = false;  // Set if inside AstInitialStaticStmt
    VAccess m_setRefLvalue;  // Set VarRefs to lvalues for pin assignments

    // VISITORS
    // Result handing
    void visit(AstNodeVarRef* nodep) override {
        // VarRef: LValue its reference
        if (m_setIfRand && !(nodep->varp() && nodep->varp()->isRand())) return;
        if (m_setRefLvalue != VAccess::NOCHANGE) nodep->access(m_setRefLvalue);
        // Linked via an input-only modport by V3LinkDot, before it was known if written
        if (AstVarXRef* const xrefp = VN_CAST(nodep, VarXRef)) {
            if (xrefp->readOnlyModport()) {
                if (nodep->access().isWriteOrRW()) {
                    nodep->v3error(
                        "Attempt to drive input-only modport: " << nodep->prettyNameQ());
                }
                xrefp->readOnlyModport(false);
            }
        }
        if (nodep->varp() && nodep->access().isWriteOrRW()) {
            if (nodep->varp()->isParam()) {
                // All parameters that did get constified happened before now
                // as V3LinkLValue runs after V3Param
                nodep->v3error("Storing to parameter variable "
                               << nodep->prettyNameQ()
                               << " in a context that is determined only at runtime");
            }
            if (m_setContinuously) {
                nodep->varp()->isContinuously(true);
                // Strength may only be specified in continuous assignment,
                // so it is needed to check only if m_setContinuously is true
                if (m_setStrengthSpecified) nodep->varp()->hasStrengthAssignment(true);
            }
            if (const AstClockingItem* const itemp
                = VN_CAST(nodep->varp()->backp(), ClockingItem)) {
                UINFO(5, "ClkOut " << nodep);
                if (itemp->outputp()) nodep->varp(itemp->outputp()->varp());
            }
            if (m_setForcedByCode) {
                nodep->varp()->setForcedByCode();
                // If a public signal is being forced in SystemVerilog and VPI
                // is enabled, mark it as forceable to ensure that the VPI
                // functions read the forced value correctly
                if (v3Global.opt.vpi()
                    && (nodep->varp()->isSigPublic() || nodep->varp()->isSigModPublic())) {
                    nodep->varp()->setForceable();
                }
            } else if (!nodep->varp()->isFuncLocal() && nodep->varp()->isReadOnly()) {
                // This is allowed with IEEE 1800-2009 module input with default value.
                // the checking now happens in V3Width::visit(AstNodeVarRef*)
                // If you were to check here, it would fail on module inputs with default value,
                // because Inputs are isReadOnly()=true, and we don't yet have visibility into
                // it being an Initial style procedure.
            }
        }
        iterateChildren(nodep);
    }

    // Nodes that start propagating down lvalues
    void visit(AstPin* nodep) override {
        VL_RESTORER(m_setRefLvalue);
        if (nodep->modVarp() && nodep->modVarp()->isWritable() && !nodep->inputExprDriver()) {
            // When the varref's were created, we didn't know the I/O state
            // Now that we do, and it's from a output, we know it's a lvalue
            m_setRefLvalue = VAccess::WRITE;
            iterateChildren(nodep);
            m_setRefLvalue = VAccess::NOCHANGE;
        } else {
            iterateChildren(nodep);
        }
    }
    void visit(AstNodeAssign* nodep) override {
        VL_RESTORER(m_setRefLvalue);
        VL_RESTORER(m_setContinuously);
        VL_RESTORER(m_setStrengthSpecified);
        {
            m_setRefLvalue = VAccess::WRITE;
            m_setContinuously = VN_IS(nodep, AssignW);
            if (const AstAssignW* const assignwp = VN_CAST(nodep, AssignW)) {
                if (assignwp->strengthSpecp()) m_setStrengthSpecified = true;
            }
            {
                VL_RESTORER(m_setForcedByCode);
                m_setForcedByCode = VN_IS(nodep, AssignForce);
                iterateAndNextNull(nodep->lhsp());
            }
            m_setRefLvalue = VAccess::NOCHANGE;
            m_setContinuously = false;
            m_setStrengthSpecified = false;
            iterateAndNextNull(nodep->rhsp());
        }

        if ((m_inInitialStatic || m_inInitialStaticStmt) && m_inFunc) {
            const bool rhsHasIO = nodep->rhsp()->exists([](const AstNodeVarRef* const refp) {
                // Exclude module I/O referenced from a function/task.
                return refp->varp() && refp->varp()->isIO()
                       && refp->varp()->lifetime() != VLifetime::NONE;
            });
            if (rhsHasIO) {
                nodep->rhsp()->v3warn(E_UNSUPPORTED,
                                      "Static variable initializer\n"
                                          << nodep->rhsp()->warnMore()
                                          << "is dependent on function/task I/O variable");
            } else {
                const bool rhsHasAutomatic
                    = nodep->rhsp()->exists([](const AstNodeVarRef* const refp) {
                          return refp->varp() && refp->varp()->lifetime().isAutomatic();
                      });
                if (rhsHasAutomatic) {
                    nodep->rhsp()->v3error("Static variable initializer\n"
                                           << nodep->rhsp()->warnMore()
                                           << "is dependent on automatic variable");
                }
            }
        }
    }
    void visit(AstTran* nodep) override {
        VL_RESTORER(m_setRefLvalue);
        m_setRefLvalue = VAccess::READWRITE;
        iterate(nodep->ap());
        iterate(nodep->bp());
        m_setRefLvalue = VAccess::READ;
        iterateNull(nodep->offp());
    }
    void visit(AstAlias* nodep) override {
        VL_RESTORER(m_setRefLvalue);
        m_setRefLvalue = VAccess::READWRITE;
        iterateChildren(nodep);
    }
    void visit(AstInitialStatic* nodep) override {
        VL_RESTORER(m_inInitialStatic);
        m_inInitialStatic = true;
        iterateChildren(nodep);
    }
    void visit(AstInitialStaticStmt* nodep) override {
        VL_RESTORER(m_inInitialStaticStmt);
        m_inInitialStaticStmt = true;
        iterateChildren(nodep);
    }
    void visit(AstRelease* nodep) override {
        VL_RESTORER(m_setRefLvalue);
        VL_RESTORER(m_setContinuously);
        VL_RESTORER(m_setForcedByCode);
        m_setRefLvalue = VAccess::WRITE;
        m_setContinuously = false;
        m_setForcedByCode = true;
        iterateAndNextNull(nodep->lhsp());
    }
    void visit(AstDeassign* nodep) override {
        VL_RESTORER(m_setRefLvalue);
        VL_RESTORER(m_setContinuously);
        m_setRefLvalue = VAccess::WRITE;
        m_setContinuously = false;
        iterateAndNextNull(nodep->lhsp());
    }
    void visit(AstFireEvent* nodep) override {
        VL_RESTORER(m_setRefLvalue);
        m_setRefLvalue = VAccess::WRITE;
        iterateAndNextNull(nodep->operandp());
    }
    void visit(AstCastDynamic* nodep) override {
        VL_RESTORER(m_setRefLvalue);
        m_setRefLvalue = VAccess::NOCHANGE;
        iterateAndNextNull(nodep->fromp());
        m_setRefLvalue = VAccess::WRITE;
        iterateAndNextNull(nodep->top());
    }
    void visit(AstFError* nodep) override {
        VL_RESTORER(m_setRefLvalue);
        iterateAndNextNull(nodep->filep());
        m_setRefLvalue = VAccess::WRITE;
        iterateAndNextNull(nodep->strp());
    }
    void visit(AstFGetS* nodep) override {
        VL_RESTORER(m_setRefLvalue);
        iterateAndNextNull(nodep->filep());
        m_setRefLvalue = VAccess::WRITE;
        iterateAndNextNull(nodep->strgp());
    }
    void visit(AstFRead* nodep) override {
        VL_RESTORER(m_setRefLvalue);
        iterateAndNextNull(nodep->filep());
        m_setRefLvalue = VAccess::WRITE;
        iterateAndNextNull(nodep->memp());
    }
    void visit(AstFScanF* nodep) override {
        VL_RESTORER(m_setRefLvalue);
        iterateAndNextNull(nodep->filep());
        m_setRefLvalue = VAccess::WRITE;
        iterateAndNextNull(nodep->exprsp());
    }
    void visit(AstSScanF* nodep) override {
        VL_RESTORER(m_setRefLvalue);
        m_setRefLvalue = VAccess::WRITE;
        iterateAndNextNull(nodep->exprsp());
    }
    void visit(AstSysIgnore* nodep) override {
        // Can't know if lvalue or not; presume not
        iterateChildren(nodep);
    }
    void visit(AstRand* nodep) override {
        VL_RESTORER(m_setRefLvalue);
        if (!nodep->urandom()) m_setRefLvalue = VAccess::READWRITE;
        iterateAndNextNull(nodep->seedp());
    }
    void visit(AstReadMem* nodep) override {
        VL_RESTORER(m_setRefLvalue);
        m_setRefLvalue = VAccess::WRITE;
        iterateAndNextNull(nodep->memp());
        m_setRefLvalue = VAccess::NOCHANGE;
        iterateAndNextNull(nodep->filenamep());
        iterateAndNextNull(nodep->lsbp());
        iterateAndNextNull(nodep->msbp());
    }
    void visit(AstTestPlusArgs* nodep) override {
        VL_RESTORER(m_setRefLvalue);
        m_setRefLvalue = VAccess::NOCHANGE;
        iterateAndNextNull(nodep->searchp());
    }
    void visit(AstValuePlusArgs* nodep) override {
        VL_RESTORER(m_setRefLvalue);
        m_setRefLvalue = VAccess::NOCHANGE;
        iterateAndNextNull(nodep->searchp());
        m_setRefLvalue = VAccess::WRITE;
        iterateAndNextNull(nodep->outp());
    }
    void visit(AstSFormat* nodep) override {
        VL_RESTORER(m_setRefLvalue);
        m_setRefLvalue = VAccess::WRITE;
        iterateAndNextNull(nodep->lhsp());
        m_setRefLvalue = VAccess::NOCHANGE;
        iterateAndNextNull(nodep->fmtp());
    }
    void visit(AstNodeDistBiop* nodep) override {
        VL_RESTORER(m_setRefLvalue);
        m_setRefLvalue = VAccess::READWRITE;
        iterateAndNextNull(nodep->lhsp());
        m_setRefLvalue = VAccess::NOCHANGE;
        iterateAndNextNull(nodep->rhsp());
    }
    void visit(AstNodeDistTriop* nodep) override {
        VL_RESTORER(m_setRefLvalue);
        m_setRefLvalue = VAccess::READWRITE;
        iterateAndNextNull(nodep->lhsp());
        m_setRefLvalue = VAccess::NOCHANGE;
        iterateAndNextNull(nodep->rhsp());
        iterateAndNextNull(nodep->thsp());
    }
    // cppcheck-suppress constParameterPointer
    void prepost_visit(AstNodeUniop* nodep) {
        VL_RESTORER(m_setRefLvalue);
        m_setRefLvalue = VAccess::WRITE;
        iterateAndNextNull(nodep->lhsp());
    }
    void visit(AstPreInc* nodep) override { prepost_visit(nodep); }
    void visit(AstPostInc* nodep) override { prepost_visit(nodep); }
    void visit(AstPreDec* nodep) override { prepost_visit(nodep); }
    void visit(AstPostDec* nodep) override { prepost_visit(nodep); }

    // Nodes that change LValue state
    void visit(AstSel* nodep) override {
        VL_RESTORER(m_setRefLvalue);
        iterateAndNextNull(nodep->fromp());
        // Only set lvalues on the from
        m_setRefLvalue = VAccess::NOCHANGE;
        iterateAndNextNull(nodep->lsbp());
    }
    void visit(AstNodeSel* nodep) override {
        VL_RESTORER(m_setRefLvalue);
        // Only set lvalues on the from
        iterateAndNextNull(nodep->fromp());
        m_setRefLvalue = VAccess::NOCHANGE;
        iterateAndNextNull(nodep->bitp());
    }
    void visit(AstCond* nodep) override {
        {
            VL_RESTORER(m_setRefLvalue);
            // The condition is only read, never a destination
            m_setRefLvalue = VAccess::NOCHANGE;
            iterateAndNextNull(nodep->condp());
        }
        iterateAndNextNull(nodep->thenp());
        iterateAndNextNull(nodep->elsep());
    }
    void visit(AstNodeStream* nodep) override {
        VL_RESTORER(m_setRefLvalue);
        // Only set lvalues on the streamed value, not on the slice size
        iterateAndNextNull(nodep->lhsp());
        m_setRefLvalue = VAccess::NOCHANGE;
        iterateAndNextNull(nodep->rhsp());
    }
    void visit(AstCellArrayRef* nodep) override {
        VL_RESTORER(m_setRefLvalue);
        // selp is not an lvalue
        m_setRefLvalue = VAccess::NOCHANGE;
        iterateAndNextNull(nodep->selp());
    }
    void visit(AstNodePreSel* nodep) override {
        if (AstSelBit* const selbitp = VN_CAST(nodep, SelBit)) selbitp->access(m_setRefLvalue);
        VL_RESTORER(m_setRefLvalue);
        // Only set lvalues on the from
        iterateAndNextNull(nodep->fromp());
        m_setRefLvalue = VAccess::NOCHANGE;
        iterateAndNextNull(nodep->rhsp());
        iterateAndNextNull(nodep->thsp());
    }
    // A cast is not a variable, e.g. in a stream target or as an output argument
    void visitCast(AstNodeExpr* const nodep) {
        if (m_setRefLvalue.isWriteOrRW()) {
            nodep->v3error("Cast is assigned, but a cast is not a variable"
                           " (IEEE 1800-2023 11.4.14.3, A.8.5).");
        }
        iterateChildren(nodep);
    }
    void visit(AstCast* nodep) override { visitCast(nodep); }
    void visit(AstCastParse* nodep) override { visitCast(nodep); }
    void visit(AstMemberRef* nodep) override {
        if (m_setRefLvalue != VAccess::NOCHANGE) {
            nodep->access(m_setRefLvalue);
            if (nodep->varp() && nodep->access().isWriteOrRW()) {
                if (const AstClockingItem* const itemp
                    = VN_CAST(nodep->varp()->backp(), ClockingItem)) {
                    UINFO(5, "ClkOut " << nodep);
                    if (itemp->outputp()) nodep->varp(itemp->outputp()->varp());
                }
            }
        } else {
            // It is the only place where the access is set to member select nodes.
            // If it doesn't have to be set to WRITE, it means that it is READ.
            nodep->access(VAccess::READ);
        }
        iterateChildren(nodep);
    }
    void visit(AstNodeFTaskRef* nodep) override {
        const AstNodeFTask* const taskp = nodep->taskp();
        // We'll deal with mismatching pins later
        if (!taskp) return;
        const V3TaskConnects tconnects
            = V3Task::taskConnects(nodep, taskp->declsp(), nullptr, false);
        for (const auto& tconnect : tconnects) {
            const AstVar* const portp = tconnect.first;
            const AstArg* const argp = tconnect.second;
            if (!argp) continue;
            AstNodeExpr* const pinp = argp->exprp();
            if (!pinp) continue;
            VL_RESTORER(m_setRefLvalue);
            m_setRefLvalue = portp->direction().pinAccess();
            iterate(pinp);
        }
        if (nodep->withp()) iterate(nodep->withp());
    }
    void visit(AstConstraint* nodep) override {
        VL_RESTORER(m_setIfRand);
        m_setIfRand = true;
        iterateChildren(nodep);
    }
    void visit(AstNodeFTask* nodep) override {
        VL_RESTORER(m_inFunc);
        m_inFunc = true;
        iterateChildren(nodep);
    }

    void visit(AstNode* nodep) override { iterateChildren(nodep); }

public:
    // CONSTRUCTORS
    LinkLValueVisitor(AstNode* nodep, VAccess start)
        : m_setRefLvalue{start} {
        iterate(nodep);
    }
    ~LinkLValueVisitor() override = default;
};

//######################################################################
// Link class functions

static bool plainNet(const AstVar* varp) { return varp && varp->varType().isPlainNet(); }

enum class PortActual : uint8_t { NET, VALUE, UNRESOLVED };

// Use the constant evaluator after specialization so functions, casts and parameter
// expressions use the same rules as other constant selects.
static bool constantPortSelect(AstNodePreSel* selp) {
    if (!VN_IS(selp->rhsp(), Const)) V3Const::constifyParamsNoWarnEdit(selp->rhsp());
    if (selp->thsp() && !VN_IS(selp->thsp(), Const)) {
        V3Const::constifyParamsNoWarnEdit(selp->thsp());
    }
    return VN_IS(selp->rhsp(), Const) && (!selp->thsp() || VN_IS(selp->thsp(), Const));
}

// Separate collapsible nets from values that drive only into the instance.
static PortActual collectPortNets(AstNode* exprp, std::vector<AstVar*>& nets) {
    if (!exprp) return PortActual::NET;  // Open input
    if (AstReplicate* const repp = VN_CAST(exprp, Replicate)) {
        // The parser wraps a concatenation in a one-element replication.
        if (repp->countp()->isOne()) return collectPortNets(repp->srcp(), nets);
        return VN_IS(repp->countp(), Const) ? PortActual::VALUE : PortActual::UNRESOLVED;
    }
    if (AstConcat* const concatp = VN_CAST(exprp, Concat)) {
        const PortActual lhs = collectPortNets(concatp->lhsp(), nets);
        const PortActual rhs = collectPortNets(concatp->rhsp(), nets);
        if (lhs == PortActual::VALUE || rhs == PortActual::VALUE) return PortActual::VALUE;
        if (lhs == rhs) return lhs;
        return PortActual::UNRESOLVED;
    }
    AstNode* basep = exprp;
    while (const AstNodePreSel* const selp = VN_CAST(basep, NodePreSel)) basep = selp->fromp();
    if (const AstNodeVarRef* const refp = VN_CAST(basep, NodeVarRef)) {
        AstVar* const varp = refp->varp();
        if (varp && (varp->varType() == VVarType::VAR || varp->isParam()))
            return PortActual::VALUE;
        if (varp && VN_IS(refp, VarRef)
            && (plainNet(varp) || varp->varType() == VVarType::TRI0
                || varp->varType() == VVarType::TRI1)) {
            while (AstNodePreSel* const selp = VN_CAST(exprp, NodePreSel)) {
                if (!constantPortSelect(selp)) return PortActual::VALUE;
                exprp = selp->fromp();
            }
            nets.push_back(varp);
            return PortActual::NET;
        }
        return PortActual::UNRESOLVED;
    }
    if (!VN_IS(basep, NodeExpr) || VN_IS(basep, Dot) || VN_IS(basep, ParseRef)
        || VN_IS(basep, UnlinkedRef) || VN_IS(basep, MemberRef) || VN_IS(basep, StructSel)
        || VN_IS(basep, NodeSel) || VN_IS(basep, Sel))
        return PortActual::UNRESOLVED;
    return PortActual::VALUE;
}

// A local continuous driver or a child inout can drive back through an input port
// when the port and its external connections are collapsible nets (IEEE 23.3.3.1).
static void coerceInputNets(AstNetlist* rootp) {
    if (v3Global.opt.hierChild()) {
        for (AstNode* stmtp = rootp->topModulep()->stmtsp(); stmtp; stmtp = stmtp->nextp()) {
            AstVar* const varp = VN_CAST(stmtp, Var);
            if (varp && varp->isInput() && v3Global.opt.hierCoercedInput(varp->name())) {
                varp->direction(VDirection::INOUT);
            }
        }
    }
    std::unordered_map<AstVar*, std::vector<AstVar*>> parents;
    std::unordered_map<AstVar*, std::vector<AstPin*>> exprPins;
    std::unordered_set<AstVar*> unresolvedActual;
    std::unordered_set<AstVar*> connectedToNet;
    std::vector<AstVar*> driven;
    const auto recordPin = [&](AstPin* pinp) {
        AstVar* const portp = pinp->modVarp();
        if (!portp || pinp->param()
            || (!portp->isInput() && !portp->isInout() && !portp->direction().isOutput()))
            return;
        std::vector<AstVar*> nets;
        const PortActual actual = collectPortNets(pinp->exprp(), nets);
        if (actual != PortActual::NET) {
            if (!portp->isInput()) return;
            if (actual == PortActual::VALUE) {
                exprPins[portp].push_back(pinp);
            } else {
                unresolvedActual.insert(portp);
            }
            return;
        }
        if (portp->isInput()) connectedToNet.insert(portp);
        for (AstVar* const actualp : nets) {
            if (!actualp->isInput()) continue;
            parents[portp].push_back(actualp);
            if (portp->isInout() || portp->direction().isOutput()) driven.push_back(portp);
        }
    };
    // Index expressions can refer to types that exist only in the specialized module.
    for (AstNodeModule* const modp : rootp->modulespList()) {
        if (!modp->dead()) modp->foreach(recordPin);
    }
    const auto coerce = [&](AstVar* varp) {
        if (!varp->isInput() || !plainNet(varp) || unresolvedActual.count(varp)) return;
        const auto found = exprPins.find(varp);
        if (found == exprPins.end() && !connectedToNet.count(varp)) return;
        if (found != exprPins.end()) {
            for (AstPin* const pinp : found->second) pinp->inputExprDriver(true);
        }
        varp->direction(VDirection::INOUT);
        // Keep the declared input direction until width checking has adapted its connections.
        driven.push_back(varp);
    };
    rootp->foreach([&](AstAssignW* assignp) {
        const AstVarRef* const refp = VN_CAST(assignp->lhsp()->baseFromp(false), VarRef);
        if (refp && plainNet(refp->varp())) coerce(refp->varp());
    });
    while (!driven.empty()) {
        AstVar* const driverp = driven.back();
        const auto found = parents.find(driverp);
        driven.pop_back();
        if (found == parents.end()) continue;
        for (AstVar* const actualp : found->second) {
            // An output can drive through the parent's input when it connects to an external net.
            if (!driverp->direction().isOutput() || connectedToNet.count(actualp)) coerce(actualp);
        }
    }
}

void V3LinkLValue::linkLValue(AstNetlist* nodep, bool paramed) {
    UINFO(4, __FUNCTION__ << ": ");
    if (paramed) coerceInputNets(nodep);
    { LinkLValueVisitor{nodep, VAccess::NOCHANGE}; }  // Destruct before checking
    V3Global::dumpCheckGlobalTree("linklvalue", 0, dumpTreeEitherLevel() >= 6);
}
void V3LinkLValue::linkLValueSet(AstNode* const nodep, const VAccess access) {
    // Called by later link functions when it is known a node needs
    // to be converted to a lvalue.
    UINFO(9, __FUNCTION__ << ": ");
    { LinkLValueVisitor{nodep, access}; }
}
