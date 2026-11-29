// -*- mode: C++; c-file-style: "cc-mode" -*-
//*************************************************************************
// DESCRIPTION: Verilator: Interface between randomize() lowering and constraint solvers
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
// V3Randomize is split into a solver-neutral front end (V3Randomize.cpp) and
// a constraint solver back-end. The back-end for the run is a V3SolverBackend
// held by V3Global, which creates a V3SolverLowering for each V3Randomize pass.
//
// The front end owns pre/post_randomize callbacks, rand_mode/constraint_mode
// state, __VBasicRand (randomization of unconstrained variables), argument
// handling and the capture of inline 'with' expressions. A back-end owns
// everything emitted to solve the constraints of a randomize site: a class
// randomize(), a randomize() with {...}, a std::randomize() with {...} and a
// randomize(null). Each site is lowered by a single hook, which the front end
// calls at a fixed point of its own lowering.
//
// Contract between the front end and a back-end's V3SolverLowering:
//  * Input: the AST marked by RandomizeMarkVisitor (AstNodeExpr::user1() set
//    on expressions depending on a randomized variable), the constraint blocks
//    of the class, the rand_mode/constraint_mode state (RandomizeMode in
//    user1() of the variables and constraints, the mode arrays in
//    RandModeVars), and, for inline sites, the captured 'with' items.
//  * Variable ownership: __VBasicRand skips variables with AstVar::user3()
//    set. The front end sets it on variables named in a class's own
//    constraints; a back-end sets it on any other variable it assigns, before
//    the front end emits __VBasicRand for the class.
//  * Output: a site hook either returns the solver result for the front end
//    to combine with __VBasicRand, or for inline sites, where the order of
//    __VBasicRand against the solver call matters, assigns the function's
//    return value itself. All other statements go into the given function,
//    or into members the back-end creates.
//  * Constraint items are consumed: the front end deletes every AstConstraint
//    once all sites are lowered, so a back-end may unlink or rewrite items.
//  * A back-end runs within the V3Randomize pass, and may use the AstNode
//    user fields that pass documents.
//
//*************************************************************************

#include "V3PchAstNoMT.h"  // VL_MT_DISABLED_CODE_UNIT

#include "V3SolverBackend.h"

#include "V3MemberMap.h"
#include "V3Randomize.h"

RandomizeVarNames::RandomizeVarNames(AstNetlist* nodep) {
    VMemberMap memberMap;
    nodep->foreach([&](const AstClass* classp) {
        if (!classp->extendsp()) return;
        for (const AstNode* const declp : classp->memberspList()) {
            const AstVar* const varp = VN_CAST(declp, Var);
            // A state property may also identify a disable-soft dependency.
            if (!varp || !varp->isClassMember()) continue;
            for (const AstClassExtends* basep = classp->extendsp(); basep;
                 basep = basep->classp()->extendsp()) {
                if (VN_IS(memberMap.findMember(basep->classp(), varp->name()), Var)) {
                    // Distinct declaring classes may have the same name in different packages.
                    m_shadowNames.emplace(varp, "__Vshadow_" + cvtToStr(m_shadowNames.size())
                                                    + "__" + varp->name());
                    break;
                }
            }
        }
    });
}

AstVar* RandModeVars::randModeVarp(AstNodeModule* classp) {
    while (classp) {
        if (classp->user2p()) return VN_AS(classp->user2p(), Var);
        AstClass* const cp = VN_CAST(classp, Class);
        if (!cp || !cp->extendsp()) return nullptr;
        classp = cp->extendsp()->classp();
    }
    return nullptr;
}

static AstNodeStmt* newModeGuard(AstNodeExpr* const modesp, uint32_t index, AstNodeStmt* stmtp) {
    FileLine* const fl = stmtp->fileline();
    AstDynArraySel* const atp = new AstDynArraySel{fl, modesp, new AstConst{fl, index}};
    atp->dtypeSetUInt32();
    return new AstIf{fl, atp, stmtp};
}

AstNodeStmt* RandModeVars::wrapIfMode(const RandomizeMode mode, AstVar* modeVarp,
                                      AstNodeStmt* stmtp) {
    if (!mode.usesMode) return stmtp;
    AstNodeModule* const modp = VN_AS(modeVarp->user2p(), NodeModule);
    return newModeGuard(new AstVarRef{stmtp->fileline(), modp, modeVarp, VAccess::READ},
                        mode.index, stmtp);
}

void RandModeVars::addConstraintOrigin(AstConstraint* copyp, AstConstraint* declp, AstVar* rootp,
                                       const std::vector<AstVar*>& path, AstConstraintIf* guardp,
                                       AstConstraintIf* typeGuardp, AstFunc* tagp, unsigned tag) {
    ConstraintOrigin origin{declp, {rootp}, guardp, typeGuardp, nullptr, 0};
    origin.path.insert(origin.path.end(), path.begin(), path.end());
    const auto it = m_constraintOrigins.find(declp);
    if (it != m_constraintOrigins.end()) {
        origin.declp = it->second.declp;
        origin.path.insert(origin.path.end(), it->second.path.begin(), it->second.path.end());
    }
    if (tagp && std::all_of(origin.path.begin(), origin.path.end(), [](const AstVar* varp) {
            return VN_IS(varp->dtypep()->skipRefp(), ClassRefDType);
        })) {
        // Registration and resize helpers also execute outside the inline constraint body.
        origin.scalarTagp = tagp;
        origin.scalarTag = tag;
    }
    m_constraintOrigins.emplace(copyp, std::move(origin));
}

AstNodeStmt* RandModeVars::wrapIfOwner(VMemberMap& memberMap, const AstConstraint* constrp,
                                       AstNodeStmt* stmtp) const {
    const auto it = m_constraintOrigins.find(constrp);
    if (it == m_constraintOrigins.end()) return stmtp;
    AstVar* const rootp = it->second.path.front();
    const RandomizeMode rootMode = {.asUQuad = rootp->user1()};
    if (rootMode.usesMode) {
        AstClass* const classp = VN_AS(rootp->user2p(), Class);
        AstVar* const modep
            = rootp->lifetime().isStatic() ? staticRandModeVarp(classp) : randModeVarp(classp);
        stmtp = wrapIfMode(rootMode, modep, stmtp);
    }
    if (it->second.guardp && !it->second.scalarTagp) return stmtp;
    FileLine* const fl = stmtp->fileline();
    AstNodeExpr* pathp = nullptr;
    AstNodeExpr* condp = nullptr;
    for (AstVar* const varp : it->second.path) {
        if (pathp) {
            AstMemberRef* const fieldp = new AstMemberRef{fl, pathp, varp};
            if (AstNodeExpr* const castp = V3Randomize::narrowReceiver(
                    memberMap, fieldp->fromp(), VN_AS(varp->user2p(), Class))) {
                fieldp->fromp(castp);
                AstNodeExpr* const matchp
                    = new AstNeq{fl, castp->cloneTree(false), new AstConst{fl, AstConst::Null{}}};
                condp = new AstLogAnd{fl, condp, matchp};
            }
            pathp = fieldp;
        } else {
            pathp = new AstVarRef{fl, VN_AS(varp->user2p(), NodeModule), varp, VAccess::READ};
        }
        AstNodeExpr* const nonnullp
            = new AstNeq{fl, pathp->cloneTree(false), new AstConst{fl, AstConst::Null{}}};
        condp = condp ? new AstLogAnd{fl, condp, nonnullp} : nonnullp;
    }
    if (AstFunc* const tagp = it->second.scalarTagp) {
        AstMethodCall* const callp = new AstMethodCall{fl, pathp, tagp->name()};
        callp->taskp(tagp);
        callp->dtypeFrom(tagp);
        AstEq* const eqp = new AstEq{fl, callp, new AstConst{fl, it->second.scalarTag}};
        condp = new AstLogAnd{fl, condp, eqp};
    } else {
        pathp->deleteTree();
    }
    return new AstIf{fl, condp, stmtp};
}

AstNodeStmt* RandModeVars::wrapConstraintMode(AstClass* classp, AstConstraint* constrp,
                                              AstNodeStmt* stmtp) const {
    const auto it = m_constraintOrigins.find(constrp);
    const bool nested = it != m_constraintOrigins.end();
    if (nested) {
        constrp = it->second.declp;
        if (it->second.guardp && VN_IS(stmtp, Begin)) it->second.guardp->user4(true);
        if (it->second.typeGuardp && VN_IS(stmtp, Begin)) it->second.typeGuardp->user4(true);
    }
    const RandomizeMode mode = {.asUQuad = constrp->user1()};
    if (!mode.usesMode) return stmtp;
    if (nested && it->second.guardp) {
        // Resizing can also query the enclosing mode. The element-specific guard
        // belongs inside the foreach around the constraint setup.
        if (!VN_IS(stmtp, Begin)) return stmtp;
        AstConstraintIf* const guardp = it->second.guardp;
        FileLine* const fl = guardp->fileline();
        AstNodeExpr* const objp = VN_AS(guardp->condp(), Neq)->lhsp()->cloneTree(false);
        AstClass* const ownerp = VN_AS(objp->dtypep()->skipRefp(), ClassRefDType)->classp();
        AstNodeExpr* modesp;
        if (constrp->isStatic()) {
            AstVar* const varp = staticConstraintModeVarp(ownerp);
            modesp = new AstVarRef{fl, VN_AS(varp->user2p(), NodeModule), varp, VAccess::READ};
            objp->deleteTree();
        } else {
            modesp = new AstMemberRef{fl, objp, constraintModeVarp(ownerp)};
        }
        AstDynArraySel* const enabledp
            = new AstDynArraySel{fl, modesp, new AstConst{fl, mode.index}};
        enabledp->dtypeSetBit();
        guardp->condp(new AstLogAnd{fl, guardp->condp()->unlinkFrBack(), enabledp});
        return stmtp;
    }
    if (nested) {
        classp = VN_AS(it->second.path.back()->dtypep()->skipRefp(), ClassRefDType)->classp();
    }
    AstVar* const modeVarp
        = constrp->isStatic() ? staticConstraintModeVarp(classp) : constraintModeVarp(classp);
    if (!nested || constrp->isStatic()) return wrapIfMode(mode, modeVarp, stmtp);

    FileLine* const fl = stmtp->fileline();
    AstNodeExpr* ownerp = nullptr;
    for (AstVar* const varp : it->second.path) {
        if (ownerp) {
            ownerp = new AstMemberRef{fl, ownerp, varp};
        } else {
            ownerp = new AstVarRef{fl, VN_AS(varp->user2p(), NodeModule), varp, VAccess::READ};
        }
    }
    return newModeGuard(new AstMemberRef{fl, ownerp, modeVarp}, mode.index, stmtp);
}

AstVar* RandModeVars::staticConstraintModeVarp(AstClass* classp) const {
    const auto it = m_staticConstraintModeVars.find(classp);
    if (it != m_staticConstraintModeVars.end()) return it->second;
    if (AstClassExtends* const extendsp = classp->extendsp()) {
        return staticConstraintModeVarp(extendsp->classp());
    }
    return nullptr;
}

AstVar* RandModeVars::staticRandModeVarp(AstClass* classp) const {
    const auto it = m_staticRandModeVars.find(classp);
    if (it != m_staticRandModeVars.end()) return it->second;
    if (AstClassExtends* const extendsp = classp->extendsp()) {
        return staticRandModeVarp(extendsp->classp());
    }
    return nullptr;
}

AstVar* RandModeVars::constraintModeVarp(AstClass* classp) {
    if (classp->user4p()) return VN_AS(classp->user4p(), Var);
    if (AstClassExtends* const extendsp = classp->extendsp()) {
        return constraintModeVarp(extendsp->classp());
    }
    return nullptr;
}
