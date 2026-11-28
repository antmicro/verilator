// -*- mode: C++; c-file-style: "cc-mode" -*-
//*************************************************************************
// DESCRIPTION: Verilator: Generate randomization procedures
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
// V3Randomize's Transformations:
//
// Each randomize() method call:
//      Mark class of object on which randomize() is called
// Mark all classes that inherit from previously marked classed
// Mark all classes whose instances are randomized member variables of marked classes
// Each marked class:
//      * define a virtual randomize() method that randomizes its random variables
// Each call to randomize():
//      * define __Vrandwith### functions for randomize() calls with inline constraints and
//        put then into randomized classes
//      * replace calls to randomize() that use inline constraints with calls to __Vrandwith###
//        functions
// The constraints of each randomize() are lowered by the constraint solver
// back-end (V3SolverBackend.h); this file is the solver-neutral front end.
//
//*************************************************************************

#include "V3PchAstNoMT.h"  // VL_MT_DISABLED_CODE_UNIT

#include "verilatedos.h"

#include "V3Randomize.h"

#include "V3Ast.h"
#include "V3Const.h"
#include "V3ConstPool.h"
#include "V3Error.h"
#include "V3FileLine.h"
#include "V3Global.h"
#include "V3MemberMap.h"
#include "V3SolverBackend.h"
#include "V3Stats.h"
#include "V3UniqueNames.h"

#include <queue>
#include <set>
#include <tuple>
#include <utility>

VL_DEFINE_DEBUG_FUNCTIONS;

// ######################################################################
// General file-level definitions

static constexpr const char* NESTED_SOLVE_FUNC_NAME = "__VrandomizeNested";
static constexpr const char* BASIC_RANDOMIZE_FUNC_NAME = "__VBasicRand";

void V3Randomize::addReceiverWalk(const RandModeVars& modes, VMemberMap& memberMap,
                                  AstNodeFTask* taskp, AstClass* rootp, AstVar* resultp) {
    FileLine* const fl = taskp->fileline();
    const auto& types = modes.receiverGraph(rootp);
    const auto bucket = [&](size_t i, VAccess access) {
        return new AstVarRef{fl, rootp, types[i].listp, access};
    };
    AstCStmt* const walkp = new AstCStmt{fl, "{ VlRandReceiverWalk __Vwalk;\n"};
    for (size_t i = 0; i < types.size(); ++i) {
        walkp->add(bucket(i, VAccess::WRITE));
        walkp->add(".clear();\n");
    }
    AstClassRefDType* const selfp = VN_AS(types.front().queuep->subDTypep(), ClassRefDType);
    walkp->add("__Vwalk.add(0, ");
    walkp->add(bucket(0, VAccess::READWRITE));
    walkp->add(", ");
    walkp->add(new AstThisRef{fl, selfp});
    walkp->add(");\n");
    walkp->add("while (__Vwalk.next()) {\n");
    walkp->add("switch (__Vwalk.type()) {\n");
    for (size_t i = 0; i < types.size(); ++i) {
        const auto& type = types[i];
        walkp->add("case " + cvtToStr(i) + ": { const auto __Vreceiver = ");
        walkp->add(bucket(i, VAccess::READ));
        walkp->add(".at(__Vwalk.slot());\n");
        const auto receiver = [&]() {
            AstCExpr* const exprp = new AstCExpr{fl, "__Vreceiver"};
            exprp->dtypep(type.queuep->subDTypep());
            return exprp;
        };
        for (const auto& edge : type.edges) {
            AstVar* const fieldp = edge.first;
            const RandomizeMode mode = {.asUQuad = fieldp->user1()};
            if (mode.usesMode) {
                const bool shared = fieldp->lifetime().isStatic();
                AstVar* const modesp = shared ? modes.staticRandModeVarp(type.classp)
                                              : RandModeVars::randModeVarp(type.classp);
                AstNodeExpr* const arrayp
                    = shared ? static_cast<AstNodeExpr*>(
                                   new AstVarRef{fl, type.classp, modesp, VAccess::READ})
                             : static_cast<AstNodeExpr*>(new AstMemberRef{fl, receiver(), modesp});
                walkp->add("if (");
                walkp->add(new AstDynArraySel{fl, arrayp, new AstConst{fl, mode.index}});
                walkp->add(") ");
            }
            AstNodeExpr* sourcep = new AstMemberRef{fl, receiver(), fieldp};
            std::string element;
            size_t depth = 0;
            for (AstNodeDType* dtp = fieldp->dtypep()->skipRefp(); !VN_IS(dtp, ClassRefDType);
                 dtp = dtp->subDTypep()->skipRefp()) {
                const std::string next = "__Vedge" + cvtToStr(depth++);
                walkp->add("for (const auto& " + next + " : ");
                if (sourcep)
                    walkp->add(sourcep);
                else
                    walkp->add(element);
                if (VN_IS(dtp, UnpackArrayDType)) walkp->add(".m_storage");
                sourcep = nullptr;
                walkp->add(") ");
                element = VN_IS(dtp, AssocArrayDType) ? next + ".second" : next;
            }
            walkp->add("{ const auto& __Vchild = ");
            if (sourcep)
                walkp->add(sourcep);
            else
                walkp->add(element);
            walkp->add(";\n");
            for (size_t derived : types[edge.second].derived) {
                walkp->add("if (!__Vwalk.addDerived(" + cvtToStr(derived) + ", ");
                walkp->add(bucket(derived, VAccess::READWRITE));
                walkp->add(", __Vchild)) ");
            }
            walkp->add("__Vwalk.add(" + cvtToStr(edge.second) + ", ");
            walkp->add(bucket(edge.second, VAccess::READWRITE));
            walkp->add(", __Vchild); }\n");
        }
        walkp->add("break; }\n");
    }
    walkp->add(resultp ? "} }\nwhile (__Vwalk.hasObject()) {\n"
                       : "} }\nwhile (__Vwalk.hasChild()) {\n");
    walkp->add(new AstVarRef{fl, rootp, modes.receiverSlot(rootp), VAccess::WRITE});
    walkp->add(" = __Vwalk.slot();\nswitch (__Vwalk.type()) {\n");
    for (size_t i = 0; i < types.size(); ++i) {
        walkp->add("case " + cvtToStr(i) + ": {\n");
        if (resultp) {
            AstFunc* const localp
                = newRandomizeFunc(memberMap, types[i].classp, "__VBasicRandLocal");
            AstVarRef* const slotp
                = new AstVarRef{fl, rootp, modes.receiverSlot(rootp), VAccess::READ};
            AstNodeExpr* const receiverp = new AstQueueSel{fl, bucket(i, VAccess::READ), slotp};
            AstMethodCall* const callp = new AstMethodCall{fl, receiverp, localp->name()};
            callp->taskp(localp);
            callp->dtypeFrom(localp);
            walkp->add(
                new AstAssign{fl, new AstVarRef{fl, resultp, VAccess::WRITE},
                              new AstAnd{fl, new AstVarRef{fl, resultp, VAccess::READ}, callp}});
        } else {
            rootp->foreachMember([&](AstClass* classp, AstConstraint* constrp) {
                if (modes.receiverList(constrp) != types[i].listp) return;
                AstTaskRef* const callp = new AstTaskRef{fl, VN_AS(constrp->user2p(), Task)};
                callp->classOrPackagep(classp);
                walkp->add(callp->makeStmt());
            });
        }
        walkp->add("break; }\n");
    }
    walkp->add("} __Vwalk.pop(); }\n");
    for (size_t i = 0; i < types.size(); ++i) {
        walkp->add(bucket(i, VAccess::WRITE));
        walkp->add(".clear();\n");
    }
    walkp->add("}");
    taskp->addStmtsp(walkp);
}

using ActiveSet = std::unordered_set<const AstClass*>;

// ######################################################################
// Determines if a class is used with randomization

enum ClassRandom : uint8_t {
    NONE,  // randomize() is not called
    IS_RANDOMIZED,  // randomize() is called
    IS_RANDOMIZED_GLOBAL,  // randomize() is called with global constraints
    IS_RANDOMIZED_INLINE,  // randomize() with args is called
    IS_STD_RANDOMIZED,  // std::randomize() is called
};

// ######################################################################
// Establishes the target of a rand_mode() call

struct RandModeTarget final {
    // MEMBERS
    AstVar* const receiverp;  // Variable that is the target of the rand_mode() call
    AstNodeExpr* const fromp;  // Expression from which the rand_mode() call originates
    AstClass* const classp;  // Class in which rand_mode should be set

    // METHODS
    static RandModeTarget get(AstNodeExpr* fromp, AstNodeModule* modp) {
        if (!fromp) return {nullptr, nullptr, VN_AS(modp, Class)};
        if (AstDynArraySel* const selp = VN_CAST(fromp, DynArraySel)) {
            return RandModeTarget::get(selp->fromp(), modp);
        }
        if (AstQueueSel* const selp = VN_CAST(fromp, QueueSel)) {
            return RandModeTarget::get(selp->fromp(), modp);
        }
        AstVar* receiverp = nullptr;
        AstClass* classp = VN_CAST(modp, Class);
        if (AstVarRef* const varrefp = VN_CAST(fromp, VarRef)) {
            receiverp = varrefp->varp();
            if (receiverp->isRand()) {
                fromp = nullptr;
                if (receiverp->lifetime().isStatic()) {
                    classp = VN_AS(varrefp->classOrPackagep(), Class);
                }
            }
        } else if (AstMemberRef* const memberRefp = VN_CAST(fromp, MemberRef)) {
            receiverp = memberRefp->varp();
            if (receiverp->isRand()) {
                fromp = memberRefp->fromp();
                classp = VN_AS(fromp->dtypep()->skipRefp(), ClassRefDType)->classp();
            }
        }
        UASSERT_OBJ(receiverp, fromp, "Unknown rand_mode() receiver");
        if (!receiverp->isRand()) {
            AstClassRefDType* const classRefDtp
                = VN_CAST(receiverp->dtypep()->skipRefp(), ClassRefDType);
            if (classRefDtp) classp = classRefDtp->classp();
        }
        return {receiverp, fromp, classp};
    }
};

// Check a rand/randc variable's type against IEEE 1800-2023 18.4's
// allowed list. Purely diagnostic: codegen sites that would otherwise
// mishandle one of these types guard themselves on V3Error::errorCount()
// rather than relying on anything checked here.
static void checkRandTypeEligibility(AstNode* contextp, AstNodeDType* dtypep, bool isRandc) {
    dtypep = dtypep->skipRefp();
    if (AstNodeDType* const subp = dtypep->subDTypep()) {
        checkRandTypeEligibility(contextp, subp, isRandc);  // Containers inherit rand/randc kind
        return;
    }
    if (VN_IS(dtypep, ClassRefDType)) {
        // rand on a class handle is legal (recursive randomization).
        // Only randc is disallowed.
        if (isRandc) {
            contextp->v3error("'randc' on an object handle (IEEE 1800-2023 18.4: object "
                              "handles shall not be declared randc)");
        }
        return;
    }
    if (const AstIfaceRefDType* const ifacep = VN_CAST(dtypep, IfaceRefDType)) {
        // A class property can only hold a *virtual* interface handle --
        // a plain interface can't be a class member at all -- so a
        // rand-qualified var landing here is always the virtual kind.
        UASSERT_OBJ(ifacep->isVirtual(), dtypep, "Non-virtual interface as class property type");
        // Not in 18.4's enumerated random-variable domain, same reasoning
        // as chandle/string/event; also generates C++ that does not
        // compile if left unchecked.
        contextp->v3error("'rand'/'randc' on a virtual interface handle (not "
                          "in IEEE 1800-2023 18.4's random-variable type domain)");
        return;
    }
    if (const AstNodeUOrStructDType* const structp = VN_CAST(dtypep, NodeUOrStructDType)) {
        if (structp->packed()) return;  // Integral by construction; members checked separately
        if (VN_IS(structp, UnionDType)) {
            contextp->v3error("'rand'/'randc' on an unpacked union (IEEE "
                              "1800-2023 18.4: unpacked unions shall not be declared as rand "
                              "or randc)");
            return;
        }
        for (AstMemberDType* const memberp : structp->memberspList()) {
            // Each unpacked-struct member independently declares its own rand/randc.
            if (memberp->rand().isRandomizable()) {
                checkRandTypeEligibility(memberp, memberp->subDTypep(), memberp->rand().isRandC());
            }
        }
        return;
    }
    const AstBasicDType* const basicp = VN_CAST(dtypep, BasicDType);
    // V3Width has already resolved every dtype by this pass, and every
    // other leaf kind (class handle, virtual interface, struct/union) was
    // already dispatched above, so a rand-qualified var's dtype can only
    // be a BasicDType here.
    UASSERT_OBJ(basicp, dtypep, "Unexpected non-basic leaf dtype for rand var");
    if (basicp->isDouble()) {
        // rand on a real variable is legal; only randc is disallowed.
        if (isRandc) {
            contextp->v3error("'randc' on a real variable (IEEE 1800-2023 18.4: "
                              "real variables shall not be declared randc)");
        }
        return;
    }
    switch (basicp->keyword()) {
    case VBasicDTypeKwd::STRING:
    case VBasicDTypeKwd::CHANDLE:
    case VBasicDTypeKwd::EVENT: {
        const char* const articlep = basicp->keyword() == VBasicDTypeKwd::EVENT ? "an" : "a";
        contextp->v3error("'rand'/'randc' on " << articlep << " " << basicp->keyword().typeName()
                                               << " variable (not in IEEE 1800-2023 18.4's "
                                                  "random-variable type domain)");
        break;
    }
    default: break;
    }
}

// True if any operand is marked as random-dependent
static bool anyOpRandDependent(const AstNode* nodep) {
    if (const AstCMethodHard* const methodp = VN_CAST(nodep, CMethodHard)) {
        const AstWith* const withp = methodp->withp();
        if (withp && withp->exprp() && withp->exprp()->user1()) return true;
    }
    return (nodep->op1p() && nodep->op1p()->user1()) || (nodep->op2p() && nodep->op2p()->user1())
           || (nodep->op3p() && nodep->op3p()->user1())
           || (nodep->op4p() && nodep->op4p()->user1());
}

// For a static member of a class that is neither a base nor a derived class of classp,
// return that class, else nullptr
static const AstClass* foreignStaticClassp(const AstClass* classp, const AstVar* varp) {
    if (!varp->lifetime().isStatic()) return nullptr;
    const AstClass* const declClassp = VN_CAST(varp->aboveLoopp(), Class);
    return declClassp && !AstClass::isClassRelated(classp, declClassp) ? declClassp : nullptr;
}

// Class of a class handle, or of an array/assoc/queue of class handles, else nullptr
static AstClass* handleClassp(const AstVar* varp) {
    const AstNodeDType* dtypep = varp->dtypep()->skipRefp();
    while (const AstNodeDType* const subp = dtypep->subDTypep()) dtypep = subp->skipRefp();
    const AstClassRefDType* const classRefp = VN_CAST(dtypep, ClassRefDType);
    return classRefp ? classRefp->classp() : nullptr;
}

// Solver names and native unpacked selections use the same zero-based storage index.
AstNodeExpr* V3Randomize::normalizedArrayIndex(AstNodeExpr* arrayp, AstNodeExpr* indexp) {
    const AstUnpackArrayDType* const fixedp
        = VN_CAST(arrayp->dtypep()->skipRefp(), UnpackArrayDType);
    if (!fixedp) return indexp;
    FileLine* const fl = indexp->fileline();
    if (fixedp->lo()) {
        indexp = new AstSub{fl, indexp, new AstConst{fl, static_cast<uint32_t>(fixedp->lo())}};
    }
    const int count = fixedp->elementsConst();
    return new AstSel{fl, indexp, 0, count > 1 ? V3Number::log2b(count - 1) + 1 : 1};
}

// Rebind a receiver whose concrete type was selected by a virtual constraint.
AstNodeExpr* V3Randomize::narrowReceiver(VMemberMap& memberMap, AstNodeExpr* fromp,
                                         AstClass* declarerp, bool cloneReceiver) {
    if (!declarerp || !fromp || !fromp->dtypep()) return nullptr;
    const AstClassRefDType* const receiverp = VN_CAST(fromp->dtypep()->skipRefp(), ClassRefDType);
    if (!receiverp || receiverp->classp() == declarerp
        || !AstClass::isClassExtendedFrom(declarerp, receiverp->classp()))
        return nullptr;
    AstClass* const basep = receiverp->classp();
    const string prefix = "__VrandAs_" + declarerp->name();
    string name = prefix;
    AstFunc* funcp = nullptr;
    // Unrelated classes in different scopes can have the same name and base class.
    // Reuse a narrowing method only if it returns the exact requested class.
    for (unsigned suffix = 1; (funcp = VN_CAST(memberMap.findMember(basep, name), Func));
         ++suffix) {
        if (VN_AS(funcp->dtypep(), ClassRefDType)->classp() == declarerp) break;
        name = prefix + "__" + cvtToStr(suffix);
    }
    FileLine* const fl = fromp->fileline();
    if (!funcp) {
        AstClassRefDType* const dtypep = new AstClassRefDType{fl, declarerp, nullptr};
        v3Global.rootp()->typeTablep()->addTypesp(dtypep);
        funcp = new AstFunc{fl, name, dtypep};
        funcp->classMethod(true);
        AstCastDynamic* const castp = new AstCastDynamic{
            fl, new AstThisRef{fl, VN_AS(fromp->dtypep()->skipRefp(), ClassRefDType)},
            new AstVarRef{fl, funcp->fvarp(), VAccess::WRITE}};
        // A failed $cast leaves its destination unchanged. Repeated calls can reuse
        // the return slot when testing consecutive elements of a handle array.
        funcp->addStmtsp(new AstAssign{fl, new AstVarRef{fl, funcp->fvarp(), VAccess::WRITE},
                                       new AstConst{fl, AstConst::Null{}}});
        funcp->addStmtsp(castp->makeStmt());
        basep->addMembersp(funcp);
        memberMap.insert(basep, funcp);
    }
    AstMethodCall* const callp = new AstMethodCall{
        fl, cloneReceiver ? fromp->cloneTree(false) : fromp->unlinkFrBack(), name};
    callp->taskp(funcp);
    callp->dtypeFrom(funcp);
    return callp;
}

// True if classp reaches declClassp's members through rand class handles
static bool reachesThroughRandHandle(const AstClass* classp, const AstClass* declClassp,
                                     ActiveSet& visited) {
    return classp->existsMember([&](const AstClass*, const AstVar* varp) {
        if (!varp->rand().isRandomizable()) return false;
        const AstClass* const memberClassp = handleClassp(varp);
        if (!memberClassp) return false;
        if (AstClass::isClassExtendedFrom(memberClassp, declClassp)) return true;
        return visited.insert(memberClassp).second
               && reachesThroughRandHandle(memberClassp, declClassp, visited);
    });
}

//######################################################################
// Visitor that marks classes needing a randomize() method

class RandomizeMarkVisitor final : public VNVisitor {
    // NODE STATE
    // Cleared on Netlist
    //  AstClass::user1()       -> bool.  Set true to indicate needs randomize processing
    //  AstNodeModule::user1()  -> bool.  Set true to indicate needs std::randomize processing
    //  AstNodeExpr::user1()    -> bool.  Set true to indicate constraint expression depending on a
    //                                    randomized variable
    //  AstVar::user1()         -> bool.  Set true to indicate needs rand_mode
    //  AstVar::user2p()        -> AstNodeModule*. Pointer to containing module
    //  AstNodeFTask::user2p()  -> AstNodeModule*. Pointer to containing module
    //  AstMemberRef::user2p()  -> AstNodeModule*. Pointer to containing module
    const VNUser1InUse m_inuser1;
    const VNUser2InUse m_inuser2;

    using DerivedSet = std::unordered_set<AstClass*>;
    using BaseToDerivedMap = std::unordered_map<const AstClass*, DerivedSet>;

    VMemberMap m_memberMap;  // Cache downcasts for paths through derived properties
    std::unordered_set<const AstVar*>
        m_rootHandles;  // Child constraints belong to their declaring class
    ActiveSet m_constraintReceivers;  // Receiver classes whose child constraints were cloned
    ActiveSet m_bulkModeClasses;  // Derived constraint modes already marked for a bulk setter
    ActiveSet m_globalMembers;  // Classes reached through a rand handle
    RandModeVars& m_modeVars;  // Records the original owner of each cloned constraint
    BaseToDerivedMap m_baseToDerivedMap;  // Mapping from base classes to classes that extend them
    std::map<const AstClass*, std::vector<AstClass*>>
        m_allDerivedMap;  // As m_baseToDerivedMap, but complete before traversal
    // Virtual dispatch for constraints overridden below a random handle's declared type.
    std::map<std::pair<AstClass*, std::string>, AstFunc*> m_constraintTags;
    std::map<AstConstraint*, unsigned> m_constraintIds;
    AstClass* m_classp = nullptr;  // Current class
    AstNode* m_constraintExprGenp = nullptr;  // Current constraint or constraint if expression
    AstNodeModule* m_modp;  // Current module
    AstNodeStmt* m_stmtp = nullptr;  // Current statement
    AstNodeFTaskRef* m_stdRandCallp = nullptr;  // Current std::randomize() call
    bool m_inStdWith = false;  // True when inside a 'with {}' clause
    std::set<AstNodeVarRef*> m_staticRefs;  // References to static variables under `with` clauses
    std::set<AstConstraint*>
        m_boundConstraints;  // Constraints whose lexical reads have been bound
    unsigned m_lexicalReadId = 0;  // Serial number for generated constraint read methods
    AstWith* m_withp = nullptr;  // Current 'with' constraint node
    const AstClass* m_constraintClassp = nullptr;  // Class of the current class constraint

    // METHODS
    // Mark all rand variables in IS_RANDOMIZED_GLOBAL classes as globalConstrained
    void markGlobalConstrainedVars(AstClass* classp) {
        for (const AstClass* cp = classp; cp;
             cp = cp->extendsp() ? cp->extendsp()->classp() : nullptr) {
            for (AstNode* const memberp : cp->memberspList()) {
                AstVar* const varp = VN_CAST(memberp, Var);
                if (!varp) continue;
                if (varp->rand().isRandomizable()) varp->globalConstrained(true);
            }
        }
    }
    // Check if a variable is listed in std::randomize() arguments
    bool isVarInStdRandomizeArgs(const AstVar* varp) const {
        if (!m_inStdWith || !m_stdRandCallp) return false;

        return V3Randomize::argContainsVar(m_stdRandCallp, varp);
    }
    // True if classp, or a class derived from it, reaches declClassp through rand handles
    bool hierarchyReaches(const AstClass* classp, const AstClass* declClassp,
                          ActiveSet& visited) const {
        if (reachesThroughRandHandle(classp, declClassp, visited)) return true;
        const auto it = m_allDerivedMap.find(classp);
        if (it == m_allDerivedMap.end()) return false;
        for (const AstClass* const derivedp : it->second) {
            if (hierarchyReaches(derivedp, declClassp, visited)) return true;
        }
        return false;
    }
    // True for a static rand member of another class that neither the class of the current
    // constraint nor one derived from it reaches through rand class handles: a state
    // variable of the constraint (IEEE 1800-2023 18.4)
    bool isStateStatic(const AstVar* varp) const {
        if (!m_constraintClassp) return false;
        const AstClass* const declClassp = foreignStaticClassp(m_constraintClassp, varp);
        if (!declClassp) return false;
        ActiveSet visited;
        return !hierarchyReaches(m_constraintClassp, declClassp, visited);
    }
    void markConstraintMode(AstClass* classp, AstConstraint* constrp) {
        if (m_modeVars.isNestedConstraint(constrp)) return;
        // An instance constraint and its overrides have one mode on the concrete receiver.
        if (!constrp->isStatic()) {
            for (AstClassExtends* ep = classp->extendsp(); ep; ep = ep->classp()->extendsp()) {
                AstConstraint* const basep
                    = VN_CAST(m_memberMap.findMember(ep->classp(), constrp->name()), Constraint);
                if (basep && !basep->isStatic()) constrp = basep;
            }
        }
        RandomizeMode mode = {};
        mode.usesMode = true;
        constrp->user1(mode.asUQuad);
    }

    // Bulk mode changes act on all instance constraints of the runtime object.
    void markDerivedConstraintModes(AstClass* classp) {
        if (!m_bulkModeClasses.insert(classp).second) return;
        const auto children = m_allDerivedMap.find(classp);
        if (children == m_allDerivedMap.end()) return;
        for (AstClass* const derivedp : children->second) {
            for (AstNode* const memberp : derivedp->memberspList()) {
                AstConstraint* const constrp = VN_CAST(memberp, Constraint);
                if (constrp && !constrp->isStatic()) markConstraintMode(derivedp, constrp);
            }
            markDerivedConstraintModes(derivedp);
        }
    }

    void markMembers(const AstClass* nodep) {
        for (const AstClass* classp = nodep; classp;
             classp = classp->extendsp() ? classp->extendsp()->classp() : nullptr) {
            for (AstNode* const memberp : classp->memberspList()) {
                AstVar* const varp = VN_CAST(memberp, Var);
                if (!varp) continue;
                // If member is randomizable and of class type, mark its class
                if (varp->rand().isRandomizable()) {
                    if (AstClass* const rclassp = handleClassp(varp)) {
                        if (m_globalMembers.insert(rclassp).second) {
                            if (!rclassp->user1()) rclassp->user1(IS_RANDOMIZED_GLOBAL);
                            markGlobalConstrainedVars(rclassp);
                            markMembers(rclassp);
                            markDerived(rclassp);
                        }
                    }
                    // If the class is randomized inline, all members use rand mode
                    if (nodep->user1() == IS_RANDOMIZED_INLINE) {
                        RandomizeMode randMode = {};
                        randMode.usesMode = true;
                        varp->user1(randMode.asUQuad);
                    }
                }
            }
        }
    }
    void markDerived(const AstClass* nodep) {
        const auto it = m_baseToDerivedMap.find(nodep);
        if (it != m_baseToDerivedMap.end()) {
            for (auto* classp : it->second) {
                if (classp->user1() < nodep->user1()) {
                    classp->user1(nodep->user1());
                    markMembers(classp);
                    markDerived(classp);
                }
            }
        }
    }
    void markAllDerived() {
        for (const auto& p : m_baseToDerivedMap) {
            if (p.first->user1()) markDerived(p.first);
        }
    }
    void setPackageRefs() {
        for (AstNodeVarRef* const staticRefp : m_staticRefs) {
            AstNodeModule* const scopep = VN_AS(staticRefp->varp()->user2p(), NodeModule);
            UINFO(9, "Updated classOrPackage ref for " << staticRefp->name());
            staticRefp->classOrPackagep(scopep);
        }
    }
    void markNestedGlobalConstrainedRecurse(AstNode* nodep) {
        if (const AstVarRef* const refp = VN_CAST(nodep, VarRef)) {
            AstVar* const varp = refp->varp();
            if (varp->globalConstrained()) return;
            varp->globalConstrained(true);
        } else if (const AstMemberRef* const memberRefp = VN_CAST(nodep, MemberRef)) {
            if (memberRefp->varp()) {
                AstVar* const varp = memberRefp->varp();
                if (varp->globalConstrained()) return;
                varp->globalConstrained(true);
            }
            markNestedGlobalConstrainedRecurse(memberRefp->fromp());
        }
    }

    // The globally solved objects can be single handles or allocated elements of a
    // dynamic array, queue, fixed array or typed associative array of handles.
    static const AstClassRefDType* objectElementp(AstVar* varp) {
        AstNodeDType* dtp = varp->dtypep()->skipRefp();
        while (VN_IS(dtp, DynArrayDType) || VN_IS(dtp, QueueDType) || VN_IS(dtp, UnpackArrayDType)
               || VN_IS(dtp, AssocArrayDType)) {
            dtp = dtp->subDTypep()->skipRefp();
        }
        return VN_CAST(dtp, ClassRefDType);
    }

    AstFunc* constraintTag(AstClass* classp, const string& name, unsigned id) {
        const auto key = std::make_pair(classp, name);
        const auto it = m_constraintTags.find(key);
        if (it != m_constraintTags.end()) return it->second;
        FileLine* const fl = classp->fileline();
        AstFunc* const funcp
            = new AstFunc{fl, "__VconstraintTag_" + name, classp->findUInt32DType()};
        funcp->classMethod(true);
        funcp->isVirtual(true);
        funcp->addStmtsp(new AstAssign{fl, new AstVarRef{fl, funcp->fvarp(), VAccess::WRITE},
                                       new AstConst{fl, id}});
        classp->addMembersp(funcp);
        m_constraintTags.emplace(key, funcp);
        return funcp;
    }

    // A path through state handles and known indices can identify the randomization root.
    static bool isStateRootLink(AstNodeExpr* pathp, AstClass* targetp, AstNodeExpr* ownerp) {
        const AstClassRefDType* const dtypep = VN_CAST(pathp->dtypep()->skipRefp(), ClassRefDType);
        if (!dtypep || !AstClass::isClassExtendedFrom(targetp, dtypep->classp())
            || pathp->sameTree(ownerp))
            return false;
        while (!pathp->sameTree(ownerp)) {
            if (AstMemberRef* const partp = VN_CAST(pathp, MemberRef)) {
                if (partp->varp()->rand().isRandomizable()) return false;
                pathp = partp->fromp();
            } else if (AstNodeSel* const selp = VN_CAST(pathp, NodeSel)) {
                // A rand object handle keeps its identity. Its integral rand fields are symbolic.
                if (selp->bitp()->exists([](AstNodeExpr* exprp) {
                        AstVar* varp = nullptr;
                        if (AstVarRef* const refp = VN_CAST(exprp, VarRef)) varp = refp->varp();
                        if (AstMemberRef* const refp = VN_CAST(exprp, MemberRef))
                            varp = refp->varp();
                        return varp && varp->rand().isRandomizable() && !objectElementp(varp);
                    }))
                    return false;
                pathp = selp->fromp();
            } else {
                return false;
            }
        }
        return true;
    }

    // Keep an array operation with its receiver so both branches lower as ordinary
    // selections, reductions or size expressions on the appropriate storage.
    AstNodeExpr* rootAliasOperand(AstMemberRef* fieldp) {
        AstNodeExpr* operandp = fieldp;
        while (!operandp->dtypep()->skipRefp()->isIntegralOrPacked()) {
            AstNodeExpr* const exprp = VN_CAST(operandp->aboveLoopp(), NodeExpr);
            if (!exprp || exprp->op1p() != operandp
                || !(VN_IS(exprp, NodeSel) || VN_IS(exprp, CMethodHard) || VN_IS(exprp, MemberRef)
                     || VN_IS(exprp, StructSel)))
                break;
            if (const AstCMethodHard* const methodp = VN_CAST(exprp, CMethodHard)) {
                if (operandp == fieldp
                    && (methodp->method() == VCMethod::DYN_SIZE
                        || methodp->method() == VCMethod::ASSOC_SIZE)) {
                    m_modeVars.markRootAliasSize(fieldp->varp());
                }
            }
            operandp = exprp;
        }
        return operandp;
    }

    // Ordering and uniqueness take variable references. A soft or distribution rule also
    // associates its priority and bookkeeping with those references. Dispatch the rule
    // with its original operands, at the innermost source item.
    static bool needsAliasDirective(const AstNodeConstraintItem* itemp) {
        if (const AstConstraintExpr* const exprp = VN_CAST(itemp, ConstraintExpr)) {
            return exprp->isSoft() || exprp->isDisableSoft()
                   || exprp->exprp()->exists([](const AstDist*) { return true; });
        }
        return VN_IS(itemp, ConstraintBefore) || VN_IS(itemp, ConstraintUnique);
    }

    void rebindAliasDirective(AstNodeConstraintItem* itemp, AstClass* targetp, AstNodeExpr* ownerp,
                              AstClassRefDType* selfp) {
        std::vector<AstNodeExpr*> links;
        itemp->foreach([&](AstMemberRef* fieldp) {
            AstNodeExpr* const linkp = fieldp->fromp();
            if (!fieldp->varp()->rand().isRandomizable()
                || !isStateRootLink(linkp, targetp, ownerp))
                return;
            if (std::none_of(links.begin(), links.end(),
                             [linkp](AstNodeExpr* p) { return p->sameTree(linkp); }))
                links.push_back(linkp);
        });
        FileLine* const fl = itemp->fileline();
        for (AstNodeExpr* const linkp : links) {
            AstNodeConstraintItem* const localp = itemp->cloneTree(false);
            localp->foreach([&](AstMemberRef* fieldp) {
                if (!fieldp->varp()->rand().isRandomizable() || !fieldp->fromp()->sameTree(linkp))
                    return;
                fieldp->replaceWith(new AstVarRef{fl, targetp, fieldp->varp(), VAccess::READ});
                VL_DO_DANGLING(pushDeletep(fieldp), fieldp);
            });
            AstEq* const matchp
                = new AstEq{fl, linkp->cloneTree(false), new AstThisRef{fl, selfp}};
            VNRelinker handle;
            itemp->unlinkFrBack(&handle);
            itemp = new AstConstraintIf{fl, matchp, localp, itemp};
            handle.relink(itemp);
        }
    }

    void rebindRootAliases(AstConstraint* constrp, AstClass* targetp, AstNodeExpr* ownerp) {
        struct Operand final {
            AstMemberRef* fieldp;
            AstNodeExpr* exprp;
            unsigned depth;
        };
        std::vector<Operand> operands;
        VInsertionSet<AstNodeConstraintItem*> directives;
        constrp->foreach([&](AstMemberRef* fieldp) {
            if (!fieldp->varp()->rand().isRandomizable()
                || !isStateRootLink(fieldp->fromp(), targetp, ownerp))
                return;
            AstNodeExpr* const exprp = rootAliasOperand(fieldp);
            // The native foreach loop already iterates the actual object in either case.
            if (VN_IS(exprp->aboveLoopp(), ForeachHeader)) return;
            unsigned depth = 0;
            AstNodeConstraintItem* itemp = nullptr;
            for (AstNode* p = exprp; p != constrp; p = p->aboveLoopp()) {
                if (!itemp) itemp = VN_CAST(p, NodeConstraintItem);
                ++depth;
            }
            if (itemp && needsAliasDirective(itemp)) {
                directives.insert(itemp);
                return;
            }
            operands.push_back({fieldp, exprp, depth});
        });
        if (operands.empty() && directives.empty()) return;
        // An index can read a different alias. Finish the index before copying the selection.
        std::stable_sort(operands.begin(), operands.end(),
                         [](const Operand& a, const Operand& b) { return a.depth > b.depth; });
        AstClassRefDType* const selfp
            = new AstClassRefDType{constrp->fileline(), targetp, nullptr};
        v3Global.rootp()->typeTablep()->addTypesp(selfp);
        for (AstNodeConstraintItem* const itemp : directives) {
            rebindAliasDirective(itemp, targetp, ownerp, selfp);
        }
        for (const Operand& operand : operands) {
            AstMemberRef* const fieldp = operand.fieldp;
            FileLine* const fl = fieldp->fileline();
            AstNodeExpr* const rootFieldp
                = new AstVarRef{fl, targetp, fieldp->varp(), VAccess::READ};
            AstNodeExpr* localp = rootFieldp;
            if (operand.exprp != fieldp) {
                localp = operand.exprp->cloneTree(false);
                AstMemberRef* const copyFieldp = fieldp->clonep();
                copyFieldp->replaceWith(rootFieldp);
                VL_DO_DANGLING(pushDeletep(copyFieldp), copyFieldp);
            }
            AstEq* const selfMatchp
                = new AstEq{fl, fieldp->fromp()->cloneTree(false), new AstThisRef{fl, selfp}};
            VNRelinker handle;
            operand.exprp->unlinkFrBack(&handle);
            AstCond* const selectedp = new AstCond{fl, selfMatchp, localp, operand.exprp};
            selectedp->dtypeFrom(operand.exprp);
            handle.relink(selectedp);
        }
    }

    // A copy may be evaluated in a package unrelated to the module declaring the class.
    // Keep references that need that module's hierarchy in the original class. The normal
    // method-call rebinding below then supplies the concrete child as the receiver.
    static bool isModuleMember(const AstNode* nodep) {
        while (nodep && !VN_IS(nodep, NodeModule) && !VN_IS(nodep, NodeFTask)
               && !VN_IS(nodep, Constraint)) {
            nodep = nodep->aboveLoopp();
        }
        return VN_IS(nodep, Module) || VN_IS(nodep, Iface);
    }
    void bindLexicalReads(AstConstraint* constrp) {
        if (!m_boundConstraints.insert(constrp).second) return;
        AstClass* const classp = VN_AS(constrp->aboveLoopp(), Class);
        std::vector<AstNodeExpr*> readps;
        constrp->foreach([&](AstNodeExpr* exprp) {
            if (AstVarXRef* const refp = VN_CAST(exprp, VarXRef)) {
                if (refp->access().isReadOnly() && isModuleMember(refp->varp()->aboveLoopp()))
                    readps.push_back(exprp);
            } else if (AstFuncRef* const callp = VN_CAST(exprp, FuncRef)) {
                if (callp->taskp() && isModuleMember(callp->taskp()->aboveLoopp()))
                    readps.push_back(exprp);
            }
        });
        for (AstNodeExpr* const exprp : readps) {
            FileLine* const fl = exprp->fileline();
            AstFunc* const funcp = new AstFunc{
                fl, "__VconstraintRead" + cvtToStr(++m_lexicalReadId), exprp->dtypep()};
            funcp->classMethod(true);
            AstFuncRef* const readp = new AstFuncRef{fl, funcp};
            readp->classOrPackagep(classp);
            readp->dtypeFrom(exprp);
            if (AstFuncRef* const callp = VN_CAST(exprp, FuncRef)) {
                // Arguments belong to the constraint, including indices and random properties.
                unsigned index = 0;
                for (AstArg* const argp : callp->argspList()) {
                    if (!argp->exprp()) continue;
                    AstNodeExpr* const actualp = argp->exprp()->unlinkFrBack();
                    AstVar* const inputp = new AstVar{
                        fl, VVarType::PORT, "__Varg" + cvtToStr(++index), actualp->dtypep()};
                    inputp->direction(VDirection::INPUT);
                    inputp->funcLocal(true);
                    funcp->addDeclsp(inputp);
                    readp->addArgsp(new AstArg{fl, "", actualp});
                    argp->exprp(new AstVarRef{fl, inputp, VAccess::READ});
                }
            }
            exprp->replaceWith(readp);
            funcp->addStmtsp(
                new AstAssign{fl, new AstVarRef{fl, funcp->fvarp(), VAccess::WRITE}, exprp});
            classp->addMembersp(funcp);
            m_memberMap.insert(classp, funcp);
        }
    }

    // Process a single constraint during nested constraint cloning
    void processNestedConstraint(AstConstraint* const constrp, AstVarRef* rootVarRefp,
                                 const std::vector<AstVar*>& newPath, AstClass* targetClassp,
                                 AstFunc* tagp = nullptr) {
        std::string pathPrefix = m_modeVars.varNames.name(rootVarRefp->varp());
        AstClass* receiverp = objectElementp(rootVarRefp->varp())->classp();
        for (AstVar* const varp : newPath) {
            AstClass* const declp = VN_AS(varp->aboveLoopp(), Class);
            pathPrefix += GLOBAL_CONSTRAINT_SEPARATOR;
            // Sibling classes may introduce properties with the same name.
            if (!AstClass::isClassExtendedFrom(receiverp, declp))
                pathPrefix += declp->name() + "__";
            pathPrefix += m_modeVars.varNames.name(varp);
            receiverp = objectElementp(varp)->classp();
        }

        std::string newName = pathPrefix + GLOBAL_CONSTRAINT_SEPARATOR + constrp->name();
        const unsigned tag = tagp ? m_constraintIds.at(constrp) : 0;
        if (tagp) newName += "__Vimpl" + cvtToStr(tag);

        // Check if this constraint already exists in the target class
        // (also a constraint of a base class overridden in the member's class)
        bool isDuplicate = false;
        targetClassp->foreachMember([&](AstClass* const, AstConstraint* const existingConstrp) {
            if (existingConstrp->name() == newName) {
                // Multiple paths lead to same constraint - unsupported pattern
                isDuplicate = true;
            }
        });
        if (isDuplicate) return;

        bindLexicalReads(constrp);
        AstConstraint* const cloneConstrp = constrp->cloneTree(false);
        cloneConstrp->name(newName);
        FileLine* const fl = cloneConstrp->fileline();
        AstNodeExpr* ownerp = rootVarRefp->cloneTree(false);
        struct ObjectScope final {
            AstForeachHeader* headerp;
            AstNodeExpr* receiverp;
            AstClass* declarerp;  // Class declaring the next property on this receiver
        };
        std::vector<ObjectScope> scopes;
        bool indexed = false;
        const auto selectObject = [&](AstNodeExpr* arrayp) -> AstNodeExpr* {
            AstNodeDType* dtp = arrayp->dtypep()->skipRefp();
            if (VN_IS(dtp, ClassRefDType)) {
                scopes.push_back({nullptr, arrayp, nullptr});
                return arrayp;
            }
            indexed = true;
            while (!VN_IS(dtp, ClassRefDType)) {
                AstAssocArrayDType* const assocp = VN_CAST(dtp, AssocArrayDType);
                AstVar* const idxp
                    = new AstVar{fl, VVarType::BLOCKTEMP, "__VobjectIdx" + cvtToStr(scopes.size()),
                                 assocp ? assocp->keyDTypep() : arrayp->findIntDType()};
                idxp->usedLoopIdx(true);
                AstForeachHeader* const headerp
                    = new AstForeachHeader{fl, arrayp->cloneTree(false), idxp};
                AstNodeExpr* const indexp = V3Randomize::normalizedArrayIndex(
                    arrayp, new AstVarRef{fl, idxp, VAccess::READ});
                AstNodeExpr* selp;
                if (VN_IS(dtp, UnpackArrayDType)) {
                    selp = new AstArraySel{fl, arrayp, indexp};
                } else if (VN_IS(dtp, DynArrayDType)) {
                    selp = new AstDynArraySel{fl, arrayp, indexp};
                } else if (assocp) {
                    selp = new AstAssocSel{fl, arrayp, indexp};
                } else {
                    selp = new AstQueueSel{fl, arrayp, indexp};
                }
                dtp = selp->dtypep()->skipRefp();
                scopes.push_back({headerp, VN_IS(dtp, ClassRefDType) ? selp : nullptr, nullptr});
                arrayp = selp;
            }
            return arrayp;
        };
        if (m_modeVars.isReceiverList(rootVarRefp->varp())) {
            AstVar* const slotp = m_modeVars.receiverSlot(targetClassp);
            ownerp = new AstQueueSel{fl, ownerp,
                                     new AstVarRef{fl, targetClassp, slotp, VAccess::READ}};
            scopes.push_back({nullptr, ownerp, nullptr});
            indexed = true;
        } else {
            ownerp = selectObject(ownerp);
        }
        for (AstVar* const memberp : newPath) {
            scopes.back().declarerp = VN_AS(memberp->aboveLoopp(), Class);
            AstMemberRef* const refp = new AstMemberRef{fl, ownerp, memberp};
            refp->user2p(m_classp);
            ownerp = selectObject(refp);
        }

        // FuncRefs are converted after the traversal. Converting moves the args under the new
        // MethodCall, where foreach would not visit VarRefs or nested calls such as add(lim()).
        std::vector<AstFuncRef*> funcRefps;
        cloneConstrp->foreach([&](AstNodeExpr* exprp) {
            if (AstVarRef* const varRefp = VN_CAST(exprp, VarRef)) {
                if (!varRefp->varp()->isClassMember() || varRefp->varp()->lifetime().isStatic())
                    return;
                AstNodeExpr* const chainp = ownerp->cloneTree(false);
                AstMemberRef* const finalRefp
                    = new AstMemberRef{varRefp->fileline(), chainp, varRefp->varp()};
                finalRefp->user2p(m_classp);
                varRefp->replaceWith(finalRefp);
                VL_DO_DANGLING(pushDeletep(varRefp), varRefp);
            } else if (AstFuncRef* const funcRefp = VN_CAST(exprp, FuncRef)) {
                // Static and non-member calls are correctly qualified already
                if (funcRefp->taskp()->classMethod() && !funcRefp->taskp()->isStatic()) {
                    funcRefps.push_back(funcRefp);
                }
            }
        });
        for (AstFuncRef* funcRefp : funcRefps) {
            AstNodeExpr* const chainp = ownerp->cloneTree(false);
            AstArg* const argsp
                = funcRefp->argsp() ? funcRefp->argsp()->unlinkFrBackWithNext() : nullptr;
            AstMethodCall* const callp
                = new AstMethodCall{funcRefp->fileline(), chainp, funcRefp->name(), argsp};
            callp->taskp(funcRefp->taskp());
            callp->classOrPackagep(funcRefp->classOrPackagep());
            callp->dtypep(funcRefp->dtypep());
            callp->superReference(funcRefp->superReference());
            funcRefp->replaceWith(callp);
            VL_DO_DANGLING(pushDeletep(funcRefp), funcRefp);
        }
        funcRefps.clear();
        rebindRootAliases(cloneConstrp, targetClassp, ownerp);

        AstConstraintIf* guardp = nullptr;
        AstConstraintIf* typeGuardp = nullptr;
        if (indexed || tagp) {
            AstNodeConstraintItem* bodyp = cloneConstrp->itemsp()
                                               ? cloneConstrp->itemsp()->unlinkFrBackWithNext()
                                               : nullptr;
            if (tagp) {
                AstMethodCall* const callp
                    = new AstMethodCall{fl, ownerp->cloneTree(false), tagp->name()};
                callp->taskp(tagp);
                callp->dtypeFrom(tagp);
                typeGuardp = new AstConstraintIf{fl, new AstEq{fl, callp, new AstConst{fl, tag}},
                                                 bodyp, nullptr};
                bodyp = typeGuardp;
            }
            for (auto it = scopes.rbegin(); it != scopes.rend(); ++it) {
                if (it->receiverp) {
                    if (AstNodeExpr* const castp = V3Randomize::narrowReceiver(
                            m_memberMap, it->receiverp, it->declarerp, true)) {
                        AstNeq* const matchp
                            = new AstNeq{fl, castp, new AstConst{fl, AstConst::Null{}}};
                        bodyp = new AstConstraintIf{fl, matchp, bodyp, nullptr};
                    }
                    AstNodeExpr* const nonnullp = new AstNeq{fl, it->receiverp->cloneTree(false),
                                                             new AstConst{fl, AstConst::Null{}}};
                    nonnullp->dtypeSetBit();
                    AstConstraintIf* const ifp = new AstConstraintIf{fl, nonnullp, bodyp, nullptr};
                    if (!guardp) guardp = ifp;  // The declaring object owns the mode bit
                    bodyp = ifp;
                }
                if (it->headerp) bodyp = new AstConstraintForeach{fl, it->headerp, bodyp};
            }
            cloneConstrp->addItemsp(bodyp);
        }
        m_modeVars.addConstraintOrigin(cloneConstrp, constrp, rootVarRefp->varp(), newPath, guardp,
                                       typeGuardp, tagp, tag);
        VL_DO_DANGLING(pushDeletep(ownerp), ownerp);

        // Add constraint directly to the target class
        targetClassp->addMembersp(cloneConstrp);
        // Immediately iterate to set user1 marks, as a constraint of the target class
        VL_RESTORER(m_classp);
        m_classp = targetClassp;
        iterateConst(cloneConstrp);
    }

    // Process constraints of a class and its base classes, derived class first,
    // so an overriding constraint is cloned and the overridden one is skipped
    void processNestedConstraints(AstClass* const classp, const std::vector<AstClass*>& hierarchy,
                                  AstVarRef* rootVarRefp, const std::vector<AstVar*>& newPath,
                                  AstClass* targetClassp) {
        std::map<string, std::vector<std::pair<AstClass*, AstConstraint*>>> implementations;
        std::vector<AstConstraint*> declarations;
        std::unordered_map<string, AstConstraint*> effective;
        classp->foreachMember([&](AstClass*, AstConstraint* const constrp) {
            if (m_modeVars.isNestedConstraint(constrp)) return;
            declarations.push_back(constrp);
            effective[constrp->name()] = constrp;
        });
        std::vector<AstConstraint*> ordered;
        for (AstConstraint* const constrp : declarations) {
            if (effective.at(constrp->name()) != constrp) continue;
            implementations[constrp->name()].emplace_back(classp, constrp);
            ordered.push_back(constrp);
        }
        for (AstClass* const cp : hierarchy) {
            if (cp == classp) continue;
            for (AstNode* const memberp : cp->memberspList()) {
                AstConstraint* const constrp = VN_CAST(memberp, Constraint);
                if (!constrp || m_modeVars.isNestedConstraint(constrp)) continue;
                implementations[constrp->name()].emplace_back(cp, constrp);
                ordered.push_back(constrp);
            }
        }
        std::map<string, AstFunc*> tags;
        for (const auto& named : implementations) {
            const auto& impls = named.second;
            if (impls.size() == 1 && impls.front().first == classp) { continue; }
            for (const auto& impl : impls) {
                const auto inserted
                    = m_constraintIds.emplace(impl.second, m_constraintIds.size() + 1);
                constraintTag(impl.first, named.first, inserted.first->second);
            }
            tags.emplace(named.first, constraintTag(classp, named.first, 0));
        }
        // Declaration order sets the priority of successive soft constraints.
        for (AstConstraint* const constrp : ordered) {
            const auto it = tags.find(constrp->name());
            processNestedConstraint(constrp, rootVarRefp, newPath, targetClassp,
                                    it == tags.end() ? nullptr : it->second);
        }
    }

    // Clone constraints from nested rand class members.
    void cloneNestedConstraintsRecurse(AstVarRef* rootVarRefp, AstClass* classp,
                                       const std::vector<AstVar*>& pathToClass,
                                       AstClass* targetClassp, ActiveSet& activeClasses) {
        std::vector<AstClass*> hierarchy{classp};
        for (size_t i = 0; i < hierarchy.size(); ++i) {
            AstClass* const cp = hierarchy[i];
            const auto children = m_allDerivedMap.find(cp);
            if (children != m_allDerivedMap.end())
                hierarchy.insert(hierarchy.end(), children->second.begin(),
                                 children->second.end());
        }
        processNestedConstraints(classp, hierarchy, rootVarRefp, pathToClass, targetClassp);

        const auto visitMember = [&](AstVar* const memberVarp) {
            if (!memberVarp->rand().isRandomizable()) return;
            const AstClassRefDType* const memberClassRefp = objectElementp(memberVarp);
            if (!memberClassRefp || !memberClassRefp->classp()) return;

            AstClass* nestedClassp = memberClassRefp->classp();
            if (!activeClasses.insert(nestedClassp).second) return;
            // Its constraints are being solved with the owner, including through derived handles.
            memberVarp->globalConstrained(true);

            std::vector<AstVar*> newPath = pathToClass;
            newPath.push_back(memberVarp);
            cloneNestedConstraintsRecurse(rootVarRefp, nestedClassp, newPath, targetClassp,
                                          activeClasses);
            activeClasses.erase(nestedClassp);
        };
        classp->foreachMember([&](AstClass*, AstVar* varp) { visitMember(varp); });
        for (AstClass* const derivedp : hierarchy) {
            if (derivedp == classp) continue;
            for (AstNode* const memberp : derivedp->memberspList()) {
                if (AstVar* const varp = VN_CAST(memberp, Var)) visitMember(varp);
            }
        }
    }

    // Build the finite graph of declared types. Only live handles are enumerated by
    // the generated setup code, so a repeated type does not bound the solve depth.
    bool cloneCyclicConstraints(AstClass* rootClassp, FileLine* fl) {
        std::vector<RandModeVars::ReceiverType> types;
        std::unordered_map<AstClass*, size_t> indices;
        ActiveSet active;
        bool cyclic = false;
        bool unsupportedDirectSelf = false;
        const auto visit = [&](const auto& recurse, AstClass* classp) -> size_t {
            const auto inserted = indices.emplace(classp, types.size());
            const size_t index = inserted.first->second;
            if (!inserted.second) {
                cyclic |= active.count(classp) != 0;
                return index;
            }
            active.insert(classp);
            types.push_back({classp, nullptr, nullptr, {}, {}});
            classp->foreachMember([&](AstClass* ownerp, AstVar* fieldp) {
                if (!fieldp->rand().isRandomizable() || m_modeVars.isReceiverList(fieldp)) return;
                const auto* const directp = VN_CAST(fieldp->dtypeSkipRefp(), ClassRefDType);
                unsupportedDirectSelf |= directp && directp->classp() == ownerp;
                const AstClassRefDType* const refp = objectElementp(fieldp);
                if (!refp) return;
                const size_t next = recurse(recurse, refp->classp());
                types[index].edges.emplace_back(fieldp, next);
            });
            const auto children = m_allDerivedMap.find(classp);
            if (children != m_allDerivedMap.end()) {
                for (AstClass* childp : children->second) recurse(recurse, childp);
            }
            active.erase(classp);
            return index;
        };
        visit(visit, rootClassp);
        if (!cyclic || unsupportedDirectSelf) return false;
        for (auto& type : types) {
            // Downcast to the most specific known type before adding a live handle.
            const auto appendChildren = [&](const auto& recurse, AstClass* classp) -> void {
                const auto children = m_allDerivedMap.find(classp);
                if (children == m_allDerivedMap.end()) return;
                for (AstClass* childp : children->second) {
                    recurse(recurse, childp);
                    type.derived.push_back(indices.at(childp));
                }
            };
            appendChildren(appendChildren, type.classp);
            AstClassRefDType* const elementp = new AstClassRefDType{fl, type.classp, nullptr};
            v3Global.rootp()->typeTablep()->addTypesp(elementp);
            type.queuep = new AstQueueDType{fl, elementp, nullptr};
            v3Global.rootp()->typeTablep()->addTypesp(type.queuep);
            for (const auto& edge : type.edges) edge.first->globalConstrained(true);
        }
        AstVar* const slotp
            = new AstVar{fl, VVarType::MEMBER, rootClassp->name() + "__VconstraintReceiverIndex",
                         rootClassp->findIntDType()};
        slotp->isInternal(true);
        slotp->user2p(rootClassp);
        rootClassp->addMembersp(slotp);
        for (size_t i = 0; i < types.size(); ++i) {
            auto& type = types[i];
            AstVar* const listp = new AstVar{
                fl, VVarType::MEMBER, rootClassp->name() + "__VconstraintReceivers" + cvtToStr(i),
                type.queuep};
            listp->isInternal(true);
            listp->rand(VRandAttr::RAND);
            listp->user2p(rootClassp);
            listp->globalConstrained(true);
            rootClassp->addMembersp(listp);
            m_modeVars.addReceiverTarget(listp, i);
            type.listp = listp;
        }
        m_modeVars.setReceiverGraph(rootClassp, types, slotp);
        for (const auto& type : types) {
            AstVarRef* const rootp = new AstVarRef{fl, rootClassp, type.listp, VAccess::READ};
            std::unordered_map<string, AstConstraint*> effective;
            type.classp->foreachMember([&](AstClass*, AstConstraint* constrp) {
                if (!m_modeVars.isNestedConstraint(constrp)) effective[constrp->name()] = constrp;
            });
            type.classp->foreachMember([&](AstClass*, AstConstraint* constrp) {
                const auto it = effective.find(constrp->name());
                if (it != effective.end() && it->second == constrp)
                    processNestedConstraint(constrp, rootp, {}, rootClassp);
            });
            VL_DO_DANGLING(rootp->deleteTree(), rootp);
        }
        return true;
    }

    // A call through a base handle executes the constraints of the concrete receiver.
    // Attach child constraints to each possible receiver so virtual constraint setup
    // can include children introduced below the handle's declared type.
    void cloneReceiverConstraints(AstClass* const classp, FileLine* const fl) {
        markMembers(classp);
        if (!m_constraintReceivers.insert(classp).second) return;
        if (!cloneCyclicConstraints(classp, fl)) {
            classp->foreachMember([&](AstClass* const containingClassp, AstVar* const memberVarp) {
                if (!memberVarp->rand().isRandomizable() || m_modeVars.isReceiverList(memberVarp))
                    return;
                const AstClassRefDType* const classRefp = objectElementp(memberVarp);
                if (!classRefp) return;
                AstClass* const memberClassp = classRefp->classp();
                if (!m_globalMembers.count(memberClassp)
                    || !m_rootHandles.insert(memberVarp).second)
                    return;
                memberVarp->globalConstrained(true);
                AstVarRef* const rootp
                    = new AstVarRef{fl, containingClassp, memberVarp, VAccess::READ};
                ActiveSet activeClasses{containingClassp, memberClassp};
                cloneNestedConstraintsRecurse(rootp, memberClassp, {}, containingClassp,
                                              activeClasses);
                VL_DO_DANGLING(rootp->deleteTree(), rootp);
            });
        }
        // Every concrete receiver builds its own virtual constraint setup.
        const auto children = m_allDerivedMap.find(classp);
        if (children != m_allDerivedMap.end()) {
            for (AstClass* const childp : children->second) cloneReceiverConstraints(childp, fl);
        }
    }

    // Get randomized variables from (std::)randomize() arguments
    // and mark AstNodeModule nodes in which they are defined
    void handleRandomizeArgument(AstNodeExpr* exprp, AstVar* const varp, const bool stdRandomize) {
        // IEEE 1800-2023 18.11: "Arguments are limited to the names of properties
        // of the calling object; expressions are not allowed."
        // However, for compatibility with other simulators, we support complex
        // expressions like obj.member[idx].field in inline randomize().
        while (exprp) {
            AstVar* randVarp = nullptr;
            if (AstMemberRef* const memberRefp = VN_CAST(exprp, MemberRef)) {
                randVarp = memberRefp->varp();
                memberRefp->access(VAccess::READWRITE);
                exprp = memberRefp->fromp();
            } else if (AstArraySel* const arraySelp = VN_CAST(exprp, ArraySel)) {
                exprp = arraySelp->fromp();
                continue;  // Skip ArraySel, continue traversing
            } else if (AstDynArraySel* const selp = VN_CAST(exprp, DynArraySel)) {
                exprp = selp->fromp();
                continue;
            } else if (AstQueueSel* const selp = VN_CAST(exprp, QueueSel)) {
                selp->v3warn(E_UNSUPPORTED,
                             "Unsupported: Queue element in 'std::randomize()' argument");
                exprp = selp->fromp();
                continue;
            } else if (AstStructSel* const structSelp = VN_CAST(exprp, StructSel)) {
                exprp = structSelp->fromp();
                continue;  // Skip StructSel, continue traversing
            } else if (AstCMethodHard* const methodp = VN_CAST(exprp, CMethodHard)) {
                exprp = methodp->fromp();
                continue;
            } else if (AstVarRef* const varrefp = VN_CAST(exprp, VarRef)) {
                randVarp = varrefp->varp();
                varrefp->user1(true);
                varrefp->access(VAccess::READWRITE);
                exprp = nullptr;
            } else {
                // All invalid and unsupported expressions should be caught in V3Width
                exprp->v3fatalSrc("Unexpected expression type in randomize() argument");
            }
            UASSERT_OBJ(randVarp, exprp, "No rand variable found");
            if (randVarp == varp) return;
            AstNode* backp = randVarp;
            while (backp && !VN_IS(backp, NodeModule)) backp = backp->backp();
            if (stdRandomize) {
                UASSERT_OBJ(backp, randVarp, "No class or module found for rand variable");
                backp->user1(IS_STD_RANDOMIZED);
            } else {
                // Inline randomized then
                UASSERT_OBJ(VN_IS(backp, Class), randVarp,
                            "No class found for inline randomized variable");
                RandomizeMode randMode = {};
                randMode.usesMode = true;
                randVarp->user1(randMode.asUQuad);
                backp->user1(IS_RANDOMIZED_INLINE);
            }
        }
    }

    // VISITORS
    void visit(AstClass* nodep) override {
        VL_RESTORER(m_classp);
        VL_RESTORER(m_modp);
        m_modp = m_classp = nodep;
        iterateChildrenConst(nodep);
        if (nodep->extendsp()) {
            // Record derived class for inheritance hierarchy tracking
            const AstClass* const basep = nodep->extendsp()->classp();
            m_baseToDerivedMap[basep].insert(nodep);
        }
    }
    void visit(AstConstraint* nodep) override {
        VL_RESTORER(m_constraintClassp);
        m_constraintClassp = m_classp;
        iterateChildrenConst(nodep);
    }
    void visit(AstNodeStmt* nodep) override {
        VL_RESTORER(m_stmtp);
        m_stmtp = nodep;
        iterateChildren(nodep);
        if (!nodep->backp()) VL_DO_DANGLING(nodep->deleteTree(), nodep);
    }
    void visit(AstNodeFTaskRef* nodep) override {
        if (nodep->classOrPackagep()
            && nodep->classOrPackagep() == v3Global.rootp()->stdPackagep())
            m_stdRandCallp = nodep;
        iterateChildrenConst(nodep);
        if (nodep->name() == "rand_mode") {
            AstMethodCall* const methodCallp = VN_CAST(nodep, MethodCall);
            AstNodeExpr* const fromp = methodCallp ? methodCallp->fromp() : nullptr;
            bool valid = true;
            if (VN_IS(fromp, ArraySel)) {
                nodep->v3warn(E_UNSUPPORTED,
                              "Unsupported: 'rand_mode()' on unpacked array element");
                valid = false;
            } else if (VN_IS(fromp, StructSel)) {
                nodep->v3warn(E_UNSUPPORTED,
                              "Unsupported: 'rand_mode()' on unpacked struct element");
                valid = false;
            } else if (VN_IS(fromp, Sel)) {
                nodep->v3error("Cannot call 'rand_mode()' on packed array element");
                valid = false;
            } else if (VN_IS(fromp, DynArraySel)) {
                nodep->v3warn(E_UNSUPPORTED,
                              "Unsupported: 'rand_mode()' on dynamic array element");
                valid = false;
            } else if (VN_IS(fromp, QueueSel)) {
                nodep->v3warn(E_UNSUPPORTED, "Unsupported: 'rand_mode()' on queue element");
                valid = false;
            } else if (VN_IS(fromp, CMethodHard)) {
                fromp->v3fatalSrc("Unknown rand_mode() receiver");
            }
            if (!nodep->argsp() && VN_IS(nodep->backp(), StmtExpr)
                && !nodep->backp()->fileline()->warnIsOff(V3ErrorCode::IGNOREDRETURN)) {
                nodep->v3warn(
                    IGNOREDRETURN,
                    "Ignoring return value of non-void function (IEEE 1800-2023 13.4.1)");
                valid = false;
            }
            if (valid) {
                const RandModeTarget randModeTarget = RandModeTarget::get(fromp, m_classp);
                if ((!randModeTarget.receiverp || !randModeTarget.receiverp->isRand())
                    && !nodep->argsp()) {
                    nodep->v3error(
                        "Cannot call 'rand_mode()' as a function on non-random variable");
                    valid = false;
                } else if (!randModeTarget.classp) {
                    nodep->v3error("Cannot call 'rand_mode()' on non-random, non-class variable");
                    valid = false;
                } else if (nodep->argsp() && !VN_IS(nodep->backp(), StmtExpr)) {
                    nodep->v3error("'rand_mode()' with arguments cannot be called as a function");
                    valid = false;
                } else if (randModeTarget.receiverp && randModeTarget.receiverp->isRand()) {
                    // Called on a rand member variable
                    RandomizeMode randMode = {};
                    randMode.usesMode = true;
                    randModeTarget.receiverp->user1(randMode.asUQuad);
                } else {
                    // Called on 'this' or a non-rand class instance
                    randModeTarget.classp->foreachMember([&](AstClass*, AstVar* varp) {
                        if (!varp->isRand()) return;
                        RandomizeMode randMode = {};
                        randMode.usesMode = true;
                        varp->user1(randMode.asUQuad);
                    });
                }
            }
            if (!valid) {
                if (!nodep->argsp() && !VN_IS(nodep->backp(), StmtExpr)) {
                    nodep->replaceWith(new AstConst{nodep->fileline(), 0});
                    VL_DO_DANGLING(nodep->deleteTree(), nodep);
                } else {
                    m_stmtp->unlinkFrBack();
                }
            }
            return;
        }

        if (nodep->name() == "constraint_mode") {
            bool valid = true;
            if (nodep->argsp() && !VN_IS(nodep->backp(), StmtExpr)) {
                nodep->v3error(
                    "'constraint_mode()' with arguments cannot be called as a function");
                valid = false;
            } else if (!nodep->argsp() && VN_IS(nodep->backp(), StmtExpr)
                       && !nodep->backp()->fileline()->warnIsOff(V3ErrorCode::IGNOREDRETURN)) {
                nodep->v3warn(
                    IGNOREDRETURN,
                    "Ignoring return value of non-void function (IEEE 1800-2023 13.4.1)");
                valid = false;
            }
            AstConstraint* constrp = nullptr;
            AstClass* classp = m_classp;
            if (const AstMethodCall* const methodCallp = VN_CAST(nodep, MethodCall)) {
                if (const AstConstraintRef* const constrRefp
                    = VN_CAST(methodCallp->fromp(), ConstraintRef)) {
                    constrp = constrRefp->constrp();
                    if (constrRefp->fromp()) classp = VN_AS(constrRefp->classOrPackagep(), Class);
                } else if (AstClassRefDType* classRefDtp
                           = VN_CAST(methodCallp->fromp()->dtypep()->skipRefp(), ClassRefDType)) {
                    classp = classRefDtp->classp();
                } else {
                    nodep->v3error("Cannot call 'constraint_mode()' on a non-class variable");
                    valid = false;
                }
            }
            if (!nodep->argsp() && !constrp) {
                nodep->v3error("Cannot call 'constraint_mode()' as a function on a variable");
                valid = false;
            }
            if (valid) {
                if (constrp) {
                    markConstraintMode(VN_AS(constrp->aboveLoopp(), Class), constrp);
                } else {
                    classp->foreachMember([&](AstClass* declp, AstConstraint* memberp) {
                        markConstraintMode(declp, memberp);
                    });
                    markDerivedConstraintModes(classp);
                }
            } else {
                if (!nodep->argsp() && !VN_IS(nodep->backp(), StmtExpr)) {
                    nodep->replaceWith(new AstConst{nodep->fileline(), 0});
                    VL_DO_DANGLING(nodep->deleteTree(), nodep);
                } else {
                    m_stmtp->unlinkFrBack();
                }
            }
            return;
        }

        if (nodep->name() != "randomize") {
            // Propagate user1 from children (same pattern as visit(AstNodeExpr*))
            if (m_constraintExprGenp || m_inStdWith) {
                // Only the arguments decide whether a call depends on rand variables. The object
                // it's called on doesn't count, so a.f() isn't marked just because 'a' is rand
                for (AstNode* const argp : nodep->argspList()) {
                    if (argp->user1()) {
                        nodep->user1(true);
                        break;
                    }
                }
            }
            return;
        }
        AstClass* classp = m_classp;
        if (const AstMethodCall* const methodCallp = VN_CAST(nodep, MethodCall)) {
            if (const AstClassRefDType* const classRefp
                = VN_CAST(methodCallp->fromp()->dtypep()->skipRefp(), ClassRefDType)) {
                classp = classRefp->classp();
            }
        }
        if (classp) {
            if (!classp->user1()) classp->user1(IS_RANDOMIZED);
            cloneReceiverConstraints(classp, nodep->fileline());
        }
        if (nodep->classOrPackagep()
            && nodep->classOrPackagep() == v3Global.rootp()->stdPackagep()) {
            m_stdRandCallp = nullptr;
            for (AstArg* const argp : nodep->argspList()) {
                handleRandomizeArgument(argp->exprp(), nullptr, true);
            }
            return;
        }
        for (AstArg* const argp : nodep->argspList()) {
            // randomize(null): handle before IS_RANDOMIZED_INLINE so the
            // check-only path does not allocate unused __Vrandmode slots.
            if (const AstConst* const constp = VN_CAST(argp->exprp(), Const)) {
                UASSERT_OBJ(constp->num().isNull(), constp,
                            "Non-null AstConst arg to randomize() should have been "
                            "rejected by V3Width");
                // SMT pin only handles scalars; nested-class constraints don't cascade.
                const bool hasUnsupportedMember
                    = classp->existsMember([](const AstClass*, const AstVar* memberVarp) {
                          if (!memberVarp->rand().isRandomizable()) return false;
                          const AstNodeDType* const dtp = memberVarp->dtypep()->skipRefp();
                          return VN_IS(dtp, UnpackArrayDType) || VN_IS(dtp, DynArrayDType)
                                 || VN_IS(dtp, QueueDType) || VN_IS(dtp, AssocArrayDType)
                                 || VN_IS(dtp, WildcardArrayDType) || VN_IS(dtp, ClassRefDType);
                      });
                if (hasUnsupportedMember) {
                    nodep->v3warn(E_UNSUPPORTED,
                                  "Unsupported: 'randomize(null)' on class with rand "
                                  "container or class member");
                }
                continue;
            }
            classp->user1(IS_RANDOMIZED_INLINE);
            AstVar* fromVarp = nullptr;  // If nodep is a method call, this is its receiver
            if (AstMethodCall* methodCallp = VN_CAST(nodep, MethodCall)) {
                if (AstMemberRef* const memberRefp = VN_CAST(methodCallp->fromp(), MemberRef)) {
                    fromVarp = memberRefp->varp();
                } else {
                    AstVarRef* const varrefp = VN_AS(methodCallp->fromp(), VarRef);
                    fromVarp = varrefp->varp();
                }
            }
            handleRandomizeArgument(argp->exprp(), fromVarp, false);
        }
        // Re-mark members after the class became inline-randomized above.
        if (classp && classp->user1() == IS_RANDOMIZED_INLINE) markMembers(classp);
    }
    void visit(AstConstraintUnique* nodep) override {
        VL_RESTORER(m_constraintExprGenp);
        m_constraintExprGenp = nodep;
        iterateChildren(nodep);
    }
    void visit(AstConstraintExpr* nodep) override {
        VL_RESTORER(m_constraintExprGenp);
        m_constraintExprGenp = nodep;
        iterateChildrenConst(nodep);
    }
    void visit(AstConstraintIf* nodep) override {
        {
            VL_RESTORER(m_constraintExprGenp);
            m_constraintExprGenp = nodep;
            iterateConst(nodep->condp());
        }
        iterateAndNextConstNull(nodep->thensp());
        iterateAndNextConstNull(nodep->elsesp());
    }
    void visit(AstNodeVarRef* nodep) override {
        if (!m_constraintExprGenp) return;

        if (nodep->varp()->lifetime().isStatic()) m_staticRefs.insert(nodep);

        // Mark as randomizable if: rand-declared, or listed in std::randomize() args
        if (nodep->varp()->rand().isRandomizable() && !(m_inStdWith && m_stdRandCallp)
            && !isStateStatic(nodep->varp())) {
            nodep->user1(true);
        } else if (isVarInStdRandomizeArgs(nodep->varp())) {
            nodep->user1(true);
        }
    }
    void visit(AstMemberRef* nodep) override {
        if (!m_constraintExprGenp) return;
        iterateChildrenConst(nodep);
        const bool randObject = nodep->fromp()->user1() || VN_IS(nodep->fromp(), LambdaArgRef);
        const bool randMember = nodep->varp()->rand().isRandomizable();
        const bool inStdWith = m_inStdWith && m_stdRandCallp;
        if (randObject && randMember && !inStdWith) {
            nodep->user1(true);
        } else if (inStdWith && isVarInStdRandomizeArgs(nodep->varp())) {
            nodep->user1(true);
            // Mark parent object for constraint expression visitor
            if (VN_IS(nodep->fromp(), VarRef)) nodep->fromp()->user1(true);
        }

        if (m_withp) {
            AstNode* backp = m_withp;
            while (backp->backp()) {
                if (const AstMethodCall* const callp = VN_CAST(backp, MethodCall)) {
                    AstClassRefDType* classdtypep
                        = VN_AS(callp->fromp()->dtypep()->skipRefp(), ClassRefDType);
                    nodep->user2p(classdtypep->classp());
                    break;
                }
                backp = backp->backp();
            }
        } else {
            nodep->user2p(m_modp);
        }
    }
    void visit(AstNodeModule* nodep) override {
        VL_RESTORER(m_modp);
        m_modp = nodep;
        iterateChildrenConst(nodep);
    }
    void visit(AstNodeFTask* nodep) override {
        nodep->user2p(m_modp);
        iterateChildrenConst(nodep);
    }
    void visit(AstVar* nodep) override {
        nodep->user2p(m_modp);
        if (nodep->rand().isRandomizable()) {
            checkRandTypeEligibility(nodep, nodep->dtypep(), nodep->rand().isRandC());
        }
        iterateChildrenConst(nodep);
    }
    void visit(AstWith* nodep) override {
        VL_RESTORER(m_withp);
        m_withp = nodep;
        VL_RESTORER(m_inStdWith);
        if (m_stdRandCallp && nodep == m_stdRandCallp->withp()) m_inStdWith = true;
        iterateChildrenConst(nodep);
    }

    void visit(AstNodeExpr* nodep) override {
        iterateChildrenConst(nodep);
        if (!m_constraintExprGenp && !m_inStdWith) return;
        nodep->user1(anyOpRandDependent(nodep));
    }
    void visit(AstArg* nodep) override {
        iterateChildrenConst(nodep);
        if (!m_constraintExprGenp && !m_inStdWith) return;
        nodep->user1(nodep->exprp() && nodep->exprp()->user1());
    }
    void visit(AstDistItem* nodep) override {
        iterateChildrenConst(nodep);
        if (!m_constraintExprGenp && !m_inStdWith) return;
        nodep->user1(nodep->rangep()->user1() || nodep->weightp()->user1());
    }

    void visit(AstNode* nodep) override { iterateChildrenConst(nodep); }

public:
    // CONSTRUCTORS
    RandomizeMarkVisitor(AstNode* nodep, RandModeVars& modeVars)
        : m_modeVars{modeVars} {
        // Derived classes are needed while marking constraints, so record them first
        nodep->foreach([&](AstClass* classp) {
            if (const AstClassExtends* const extendsp = classp->extendsp()) {
                m_allDerivedMap[extendsp->classp()].push_back(classp);
            }
        });
        iterateConst(nodep);
        markAllDerived();
        setPackageRefs();
    }
    ~RandomizeMarkVisitor() override = default;
};

enum class CaptureMode : uint8_t {
    CAP_NO = 0x0,
    CAP_VALUE = 0x01,
    CAP_THIS = 0x02,
    CAP_F_SET_CLASSORPACKAGEP = 0x4,
    CAP_F_XREF = 0x8
};
CaptureMode operator|(CaptureMode a, CaptureMode b) {
    return static_cast<CaptureMode>(static_cast<uint8_t>(a) | static_cast<uint8_t>(b));
}
CaptureMode operator&(CaptureMode a, CaptureMode b) {
    return static_cast<CaptureMode>(static_cast<uint8_t>(a) & static_cast<uint8_t>(b));
}
CaptureMode mode(CaptureMode a) { return a & static_cast<CaptureMode>(0x3); }
bool hasFlags(CaptureMode a, CaptureMode flags) {
    return ((static_cast<uint8_t>(a) & 0xc & static_cast<uint8_t>(flags))
            == static_cast<uint8_t>(flags));
}

class CaptureVisitor final : public VNVisitor {
    AstArg* m_argsp = nullptr;  // Original references turned into arguments
    AstNodeModule* m_callerp;  // Module of the outer context (for capturing `this`)
    AstClass* m_targetp;  // Declared receiver of the source expression
    AstClass* m_methodClassp;  // Concrete class containing the generated method
    std::map<const AstVar*, AstVar*> m_varCloneMap;  // Map original var nodes to their clones
    std::set<std::string> m_cloneNames;  // Names of the clones in m_varCloneMap
    std::set<AstNode*> m_ignore;  // Nodes to ignore for capturing
    std::unordered_set<const AstVar*> m_constraintIterators;  // Enclosing foreach loop variables
    AstVar* m_thisp = nullptr;  // Variable for outer context's object, if necessary
    bool m_selfTarget;  // Inline class constraint randomizes the current object
    const bool m_randomizesThis;  // True for randomize() in class method

    // METHODS

    bool captureVariable(FileLine* const fileline, AstNodeVarRef* varrefp, AstVar*& varp) {
        auto it = m_varCloneMap.find(varrefp->varp());
        if (it == m_varCloneMap.end()) {
            AstVar* const newVarp = varrefp->varp()->cloneTree(false);
            newVarp->fileline(fileline);
            newVarp->varType(VVarType::BLOCKTEMP);
            newVarp->funcLocal(true);
            newVarp->funcReturn(false);
            newVarp->direction(VDirection::INPUT);
            newVarp->lifetime(VLifetime::AUTOMATIC_EXPLICIT);
            // Variables of different scopes may have the same name
            if (!m_cloneNames.emplace(newVarp->name()).second) {
                newVarp->name(newVarp->name() + "__Vcap" + cvtToStr(m_varCloneMap.size()));
            }
            m_varCloneMap.emplace(varrefp->varp(), newVarp);
            varp = newVarp;
            return true;
        }
        varp = it->second;
        return false;
    }

    template <typename T_Node>
    void fixupClassOrPackage(AstNode* memberp, T_Node refp) {
        AstNodeModule* const declClassp = VN_AS(memberp->user2p(), NodeModule);
        if (declClassp != m_methodClassp) refp->classOrPackagep(declClassp);
    }

    template <typename T_Node>
    bool isReferenceToInnerMember(T_Node nodep) {
        return VN_IS(nodep->fromp(), LambdaArgRef);
    }

    AstVar* importThisp(FileLine* fl) {
        if (!m_thisp) {
            AstClassRefDType* const refDTypep
                = new AstClassRefDType{fl, VN_AS(m_callerp, Class), nullptr};
            v3Global.rootp()->typeTablep()->addTypesp(refDTypep);
            m_thisp = new AstVar{fl, VVarType::BLOCKTEMP, "__Vthis", refDTypep};
            m_thisp->funcLocal(true);
            m_thisp->lifetime(VLifetime::AUTOMATIC_EXPLICIT);
            m_thisp->direction(VDirection::INPUT);
            m_argsp = AstNode::addNext(m_argsp, new AstArg{fl, "", new AstThisRef{fl, refDTypep}});
        }
        return m_thisp;
    }

    AstVar* getVar(AstVar* const varp) const {
        const auto it = m_varCloneMap.find(varp);
        if (it == m_varCloneMap.end()) return nullptr;
        if (it->second->isStdRandomizeArg()) return nullptr;
        return it->second;
    }

    CaptureMode getVarRefCaptureMode(AstNodeVarRef* varRefp) {
        AstNodeModule* const varModp = VN_AS(varRefp->varp()->user2p(), NodeModule);
        AstClass* const varClassp = VN_CAST(varModp, Class);
        AstClass* const callerClassp = VN_CAST(m_callerp, Class);

        const bool callerIsClass = callerClassp;
        const bool refIsXref = VN_IS(varRefp, VarXRef);
        const bool varIsFuncLocal = varRefp->varp()->isFuncLocal();
        const bool varHasAutomaticLifetime = varRefp->varp()->lifetime().isAutomatic();
        const bool varIsFieldOfCaller = AstClass::isClassExtendedFrom(callerClassp, varClassp);
        const bool varIsParam = varRefp->varp()->isParam();
        const bool varIsConstraintIterator = m_constraintIterators.count(varRefp->varp());
        if (refIsXref) return CaptureMode::CAP_VALUE | CaptureMode::CAP_F_XREF;
        if (varIsConstraintIterator) return CaptureMode::CAP_NO;
        if (varIsFuncLocal && varHasAutomaticLifetime) return CaptureMode::CAP_VALUE;
        if (varIsParam) return CaptureMode::CAP_VALUE;
        // Static var in function (will not be inlined, because it's in class)
        if (callerIsClass && varIsFuncLocal) return CaptureMode::CAP_VALUE;
        // Static class members don't need 'this' capture;
        // V3Class will move both the function and the member to __Vclpkg
        if (varIsFieldOfCaller && varRefp->varp()->lifetime().isStatic())
            return CaptureMode::CAP_NO;
        // A field on the object being randomized remains a solver variable.
        // Capturing it through the outer handle would freeze its pre-solve value.
        if (m_selfTarget && varIsFieldOfCaller) return CaptureMode::CAP_NO;
        if (callerIsClass && varIsFieldOfCaller) return CaptureMode::CAP_THIS;
        // Static member of a different class: V3Width replaces AstMemberRef with a bare
        // AstVarRef (classOrPackagep set). Capture current value as a function argument.
        if (callerIsClass && varClassp && !varIsFieldOfCaller
            && varRefp->varp()->lifetime().isStatic())
            return CaptureMode::CAP_VALUE;
        UASSERT_OBJ(!callerIsClass || !varClassp, varRefp, "Invalid reference?");
        return CaptureMode::CAP_VALUE;
    }

    void captureRefByValue(AstNodeVarRef* nodep, CaptureMode capModeFlags) {
        AstVar* newVarp;
        const bool newCapture = captureVariable(nodep->fileline(), nodep, newVarp /*ref*/);
        AstNodeVarRef* const newVarRefp = newCapture ? nodep->cloneTree(false) : nullptr;
        if (!hasFlags(capModeFlags, CaptureMode::CAP_F_SET_CLASSORPACKAGEP)) {
            // Keeping classOrPackagep will cause a broken link after inlining
            nodep->classOrPackagep(nullptr);  // AstScope will figure this out
        }
        nodep->varp(newVarp);
        if (!newCapture) return;
        if (hasFlags(capModeFlags, CaptureMode::CAP_F_XREF)) {
            AstVarRef* const notXVarRefp
                = new AstVarRef{nodep->fileline(), newVarp, VAccess::READ};
            notXVarRefp->classOrPackagep(nodep->classOrPackagep());
            nodep->replaceWith(notXVarRefp);
            VL_DO_DANGLING(nodep->deleteTree(), nodep);
            nodep = notXVarRefp;
        }
        m_ignore.emplace(nodep);
        m_argsp = AstNode::addNext(m_argsp, new AstArg{nodep->fileline(), "", newVarRefp});
    }

    void captureRefByThis(AstNodeVarRef* nodep, CaptureMode /*capModeFlags*/) {
        AstVar* const thisp = importThisp(nodep->fileline());
        AstVarRef* const thisRefp = new AstVarRef{nodep->fileline(), thisp, nodep->access()};
        thisRefp->user1(!m_targetp && nodep->user1());
        m_ignore.emplace(thisRefp);
        AstMemberRef* const memberRefp
            = new AstMemberRef{nodep->fileline(), thisRefp, nodep->varp()};
        // Propagate random-dependence marking only for randomize() in class method
        if (nodep->user1() && m_randomizesThis) memberRefp->user1(true);
        memberRefp->user2p(m_targetp);
        if (m_targetp) {
            // Selects of a member of the outer object without a random index are state
            for (AstNode *childp = nodep, *parentp = nodep->backp();
                 parentp->op1p() == childp
                 && (VN_IS(parentp, MemberRef) || VN_IS(parentp, NodeSel)
                     || VN_IS(parentp, StructSel) || VN_IS(parentp, CMethodHard))
                 && !(parentp->op2p() && parentp->op2p()->user1());
                 childp = parentp, parentp = parentp->backp()) {
                parentp->user1(false);
            }
        }
        nodep->replaceWith(memberRefp);
        VL_DO_DANGLING(pushDeletep(nodep), nodep);
        m_ignore.emplace(memberRefp);
    }

    // VISITORS

    void visit(AstConstraintForeach* const nodep) override {
        // Loop variables are local to the foreach constraint, so are never captured
        VL_RESTORER_COPY(m_constraintIterators);
        for (AstNode* const elemp : nodep->headerp()->elementspList()) {
            if (const AstVar* const varp = VN_CAST(elemp, Var))
                m_constraintIterators.emplace(varp);
        }
        iterateChildren(nodep);
    }
    void visit(AstNodeVarRef* nodep) override {
        if (m_ignore.count(nodep)) return;
        m_ignore.emplace(nodep);
        UASSERT_OBJ(nodep->varp(), nodep, "Variable unlinked");
        if (nodep->varp()->isStdRandomizeArg()) return;
        const CaptureMode capMode = getVarRefCaptureMode(nodep);
        if (mode(capMode) == CaptureMode::CAP_NO) return;
        if (mode(capMode) == CaptureMode::CAP_VALUE) captureRefByValue(nodep, capMode);
        if (mode(capMode) == CaptureMode::CAP_THIS) captureRefByThis(nodep, capMode);
    }
    void visit(AstNodeFTaskRef* nodep) override {
        if (m_ignore.count(nodep)) {
            iterateChildren(nodep);
            return;
        }
        m_ignore.emplace(nodep);
        UASSERT_OBJ(nodep->taskp(), nodep, "Task unlinked");
        iterateChildren(nodep);
        // We assume that constraint targets are not referenced this way.
        if (VN_IS(nodep, MethodCall) || VN_IS(nodep, New)) return;
        AstClass* const classp = VN_CAST(nodep->taskp()->user2p(), Class);
        if ((classp == m_callerp) && VN_IS(m_callerp, Class)) {
            AstArg* const argsp = nodep->argsp();
            if (argsp) argsp->unlinkFrBackWithNext();
            AstVar* const thisp = importThisp(nodep->fileline());
            AstVarRef* const thisRefp = new AstVarRef{
                nodep->fileline(), thisp, nodep->isPure() ? VAccess::READ : VAccess::READWRITE};
            m_ignore.emplace(thisRefp);
            AstMethodCall* const methodCallp
                = new AstMethodCall{nodep->fileline(), thisRefp, thisp->name(), argsp};
            methodCallp->taskp(nodep->taskp());
            methodCallp->dtypep(nodep->dtypep());
            nodep->replaceWith(methodCallp);
            VL_DO_DANGLING(pushDeletep(nodep), nodep);
            // Arguments are captured when the replacement is iterated
            m_ignore.emplace(methodCallp);
            return;
        }
        iterateChildren(nodep);
    }
    void visit(AstMemberRef* nodep) override {
        if (!isReferenceToInnerMember(nodep)) {
            iterateChildren(nodep);
            // Selecting from an object that is no longer random-dependent after capture
            if (!nodep->fromp()->user1()) nodep->user1(false);
            return;
        }
        AstVarRef* const varRefp
            = new AstVarRef{nodep->fileline(), nodep->varp(), nodep->access()};
        fixupClassOrPackage(nodep->varp(), varRefp);
        varRefp->user1(nodep->user1());
        nodep->replaceWith(varRefp);
        VL_DO_DANGLING(pushDeletep(nodep), nodep);
        m_ignore.emplace(varRefp);
    }
    void visit(AstMethodCall* nodep) override {
        if (!isReferenceToInnerMember(nodep) || m_ignore.count(nodep)) {
            iterateChildren(nodep);
            return;
        }
        AstArg* const argsp = nodep->argsp();
        if (argsp) argsp->unlinkFrBackWithNext();
        AstNodeFTaskRef* taskRefp = nullptr;
        if (AstTask* const taskp = VN_CAST(nodep->taskp(), Task)) {
            taskRefp = new AstTaskRef{nodep->fileline(), taskp, argsp};
        } else if (AstFunc* const taskp = VN_CAST(nodep->taskp(), Func)) {
            taskRefp = new AstFuncRef{nodep->fileline(), taskp, argsp};
        } else {
            nodep->v3fatalSrc("Node needs to point to regular method");
        }
        fixupClassOrPackage(nodep->taskp(), taskRefp);
        taskRefp->user1(nodep->user1());
        nodep->replaceWith(taskRefp);
        VL_DO_DANGLING(pushDeletep(nodep), nodep);
        m_ignore.emplace(taskRefp);
    }
    void visit(AstStructSel* nodep) override {
        iterateChildren(nodep);
        // A scope-randomized unpacked struct retains the value of its unmarked members.
        if (!m_targetp && !nodep->memberp()->parentp()->packed()
            && !nodep->memberp()->rand().isRandomizable()) {
            // A random array index still selects among the stored member values.
            nodep->user1(nodep->fromp()->exists(
                [](const AstNodeSel* selp) { return selp->bitp() && selp->bitp()->user1(); }));
        } else {
            nodep->user1(anyOpRandDependent(nodep));
        }
    }
    void visit(AstNodeExpr* nodep) override {
        iterateChildren(nodep);
        // Recompute random-dependence, as capturing may have changed the children's marking
        nodep->user1(anyOpRandDependent(nodep));
    }
    void visit(AstNode* nodep) override { iterateChildren(nodep); }

public:
    explicit CaptureVisitor(AstNode* const nodep, AstNodeModule* callerp, AstClass* const targetp,
                            bool randomizesThis = false, bool selfTarget = false,
                            AstClass* methodClassp = nullptr)
        : m_callerp{callerp}
        , m_targetp{targetp}
        , m_methodClassp{methodClassp ? methodClassp : targetp}
        , m_selfTarget{selfTarget}
        , m_randomizesThis{randomizesThis} {
        iterateAndNextNull(nodep);
    }

    // PUBLIC METHODS

    AstArg* getArgs() const { return m_argsp; }
    AstVar* getThisp() const { return m_thisp; }

    void addFunctionArguments(AstNodeFTask* funcp) const {
        for (AstArg* const argp : VNList<AstArg>{getArgs()}) {
            if (AstNodeVarRef* varrefp = VN_CAST(argp->exprp(), NodeVarRef)) {
                if ((varrefp->classOrPackagep() == m_callerp) || VN_IS(varrefp, VarXRef)) {
                    // Keeping classOrPackagep will cause a broken link after inlining
                    varrefp->classOrPackagep(nullptr);
                }
                funcp->addDeclsp(getVar(varrefp->varp()));
            } else {
                UASSERT_OBJ(VN_IS(argp->exprp(), ThisRef), argp->exprp(), "Wrong arg expression");
                funcp->addDeclsp(m_thisp);
            }
        }
    }
};

//######################################################################
// Visitor that defines a randomize method where needed

class RandomizeVisitor final : public VNVisitor {
    // NODE STATE
    // Cleared on Netlist
    //  AstClass::user1()       -> bool.  Set true to indicate needs randomize processing
    //  AstVar::user2p()        -> AstNodeModule*. Pointer to containing module
    //  AstNodeFTask::user2p()  -> AstNodeModule*. Pointer to containing module
    //  AstEnumDType::user2()   -> AstVarRef*. Reference to table with enum values, to clone
    //  AstClass::user2p()      -> AstVar*.  Rand mode state variable
    //  AstVar::user3()         -> bool. Handled in constraints (skipped by __VBasicRand)
    //  AstClass::user4p()      -> AstVar*.  Constraint mode state variable
    //  AstNodeFTaskRef::user4() -> bool.  Processed
    //  Other user3/user4 fields are used by the solver back-end, see V3SolverSmt.cpp
    //  AstMemberRef::user2p()  -> AstNodeModule*. Pointer to containing module
    // VNUser1InUse    m_inuser1;      (Allocated for use in RandomizeMarkVisitor)
    // VNUser2InUse    m_inuser2;      (Allocated for use in RandomizeMarkVisitor)
    const VNUser3InUse m_inuser3;
    const VNUser4InUse m_inuser4;

    // STATE
    V3UniqueNames m_inlineUniqueNames;  // For generating unique function names
    V3UniqueNames m_modeUniqueNames{"__Vmode"};  // For generating unique rand/constraint
                                                 // mode state var names
    V3UniqueNames m_inlineUniqueStdName{"__VStdrand"};
    V3UniqueNames m_uniqueNames;  // Unique names of temporaries, and of blocks holding them
    VMemberMap m_memberMap;  // Member names cached for fast lookup
    AstNodeModule* m_modp = nullptr;  // Current module
    std::unordered_map<AstNodeModule*, AstVar*> m_stdMap;  // Map from module/class to AST Var
    AstNodeFTask* m_ftaskp = nullptr;  // Current function/task
    AstNodeStmt* m_stmtp = nullptr;  // Current statement
    AstDynArrayDType* m_dynarrayDtp = nullptr;  // Dynamic array type (for rand mode)
    int m_randCaseNum = 0;  // Randcase number within a module for var naming
    std::map<std::string, AstCDType*> m_randcDtypes;  // RandC data type deduplication
    AstConstraint* m_constraintp = nullptr;  // Current constraint
    // Per-handle-type pre/post virtual wrapper presence
    std::map<AstClass*, std::pair<bool, bool>> m_prePostWrap;
    std::map<AstClass*, std::vector<AstClass*>> m_inlineReceivers;
    std::unordered_map<AstClass*, std::vector<AstClass*>>
        m_subclasses;  // Descendants in tree order
    VDouble0 m_statDescendants;  // Number of indexed ancestor/descendant pairs
    ActiveSet m_nestedCallbackClasses;  // Handle types whose dynamic type can own random children
    AstCDType* m_arraySnapshotDTypep = nullptr;  // Shared runtime snapshot type
    ActiveSet
        m_snapshotGraphFamilies;  // Base-most classes whose snapshots traverse object handles
    ActiveSet m_arraySnapshotClasses;  // Can reach rand array storage
    // Per generated method and class hierarchy, track the handles already randomized.
    std::map<std::pair<AstFunc*, AstClass*>, AstVar*> m_visitedHandleVars;
    ActiveSet m_activeClasses;  // Classes currently building randomize()
    ActiveSet m_basicVisitFamilies;  // Classes participating in recursive basic randomization
    ActiveSet m_globalConstraintOwners;  // Classes with a global constraint, with base classes
    RandModeVars& m_modeVars;  // Rand and constraint mode state and ownership
    const std::unique_ptr<V3SolverLowering> m_solverp;  // Constraint solver lowering

    // METHODS
    // Match the read in the constraint to the storage passed by reference to std::randomize.
    static bool isSimilarNode(const AstNode* readp, const AstNode* argp) {
        if (!readp || !argp) return readp == argp;
        if (readp->type() != argp->type()) return false;
        if (const AstVarRef* const refp = VN_CAST(argp, VarRef)) {
            return VN_AS(readp, VarRef)->varp() == refp->varp();
        }
        if (const AstMemberRef* const refp = VN_CAST(argp, MemberRef)) {
            const AstMemberRef* const fieldp = VN_AS(readp, MemberRef);
            return fieldp->varp() == refp->varp() && isSimilarNode(fieldp->fromp(), refp->fromp());
        }
        // Selects and pure index expressions have scalar operands. Compare the entire
        // index, including any narrowing selects that width resolution inserted.
        if (VN_IS(argp, Const))
            return VN_AS(readp, Const)->num().isCaseEq(VN_AS(argp, Const)->num());
        if (!VN_IS(argp, StructSel) && !VN_IS(argp, NodeUniop) && !VN_IS(argp, NodeBiop)
            && !VN_IS(argp, NodeTriop))
            return false;
        if (const AstNodeSel* const selp = VN_CAST(readp, NodeSel)) {
            if (!selp->bitp()->isPure()) return false;
        }
        return readp->width() == argp->width() && readp->isSame(argp)
               && isSimilarNode(readp->op1p(), argp->op1p())
               && isSimilarNode(readp->op2p(), argp->op2p())
               && isSimilarNode(readp->op3p(), argp->op3p());
    }
    AstVar* createStdRandomGenerator(AstNodeModule* const modp) {
        auto it = m_stdMap.find(modp);
        if (it == m_stdMap.end()) {
            AstVar* const stdgenp
                = new AstVar{modp->fileline(), VVarType::MEMBER, "stdrand",
                             modp->findBasicDType(VBasicDTypeKwd::RANDOM_STDGENERATOR)};
            stdgenp->fileline()->warnOff(V3ErrorCode::IMPURE, true);
            modp->addStmtsp(stdgenp);
            m_stdMap.emplace(modp, stdgenp);
            return stdgenp;
        }
        return it->second;
    }
    AstVar* getCreateRandModeVar(AstClass* const classp) {
        if (classp->user2p()) return VN_AS(classp->user2p(), Var);
        if (AstClassExtends* const extendsp = classp->extendsp()) {
            return getCreateRandModeVar(extendsp->classp());
        }
        AstVar* const randModeVarp = createModeVar(classp, "__Vrandmode");
        classp->user2p(randModeVarp);
        return randModeVarp;
    }
    AstVar* getCreateConstraintModeVar(AstClass* const classp) {
        if (classp->user4p()) return VN_AS(classp->user4p(), Var);
        if (AstClassExtends* const extendsp = classp->extendsp()) {
            return getCreateConstraintModeVar(extendsp->classp());
        }
        AstVar* const constraintModeVarp = createModeVar(classp, "__Vconstraintmode");
        classp->user4p(constraintModeVarp);
        return constraintModeVarp;
    }
    static AstVar* getConstraintModeVar(AstClass* const classp) {
        return RandModeVars::constraintModeVarp(classp);
    }
    AstVar* getCreateStaticConstraintModeVar(AstClass* const classp) {
        if (AstVar* const staticModeVarp = m_modeVars.staticConstraintModeVarp(classp)) {
            return staticModeVarp;
        }
        if (AstClassExtends* const extendsp = classp->extendsp()) {
            return getCreateStaticConstraintModeVar(extendsp->classp());
        }
        AstVar* const staticModeVarp = createStaticModeVar(classp, "__Vstaticconstraintmode");
        m_modeVars.addStaticConstraintModeVar(classp, staticModeVarp);
        return staticModeVarp;
    }
    AstVar* getStaticConstraintModeVar(AstClass* const classp) {
        return m_modeVars.staticConstraintModeVarp(classp);
    }
    AstVar* getCreateStaticRandModeVar(AstClass* const classp) {
        if (AstVar* const staticModeVarp = m_modeVars.staticRandModeVarp(classp)) {
            return staticModeVarp;
        }
        if (AstClassExtends* const extendsp = classp->extendsp()) {
            return getCreateStaticRandModeVar(extendsp->classp());
        }
        AstVar* const staticModeVarp = createStaticModeVar(classp, "__Vstaticrandmode");
        m_modeVars.addStaticRandModeVar(classp, staticModeVarp);
        return staticModeVarp;
    }
    AstVar* getStaticRandModeVar(AstClass* const classp) {
        return m_modeVars.staticRandModeVarp(classp);
    }
    AstVar* createModeVar(AstClass* const classp, const char* const name) {
        FileLine* const fl = classp->fileline();
        if (!m_dynarrayDtp) {
            m_dynarrayDtp = new AstDynArrayDType{
                fl, v3Global.rootp()->typeTablep()->findBitDType()->dtypep()};
            m_dynarrayDtp->dtypep(m_dynarrayDtp);
            v3Global.rootp()->typeTablep()->addTypesp(m_dynarrayDtp);
        }
        // MEMBER, not MODULETEMP, so V3Localize does not localize it into new().
        AstVar* const modeVarp = new AstVar{fl, VVarType::MEMBER, name, m_dynarrayDtp};
        modeVarp->user2p(classp);
        classp->addMembersp(modeVarp);
        return modeVarp;
    }
    AstVar* createStaticModeVar(AstClass* const classp, const char* const name) {
        // Create a static variable that will be shared across all instances.
        // By setting lifetime to STATIC_EXPLICIT, V3Class will move this to the class package.
        FileLine* const fl = classp->fileline();
        if (!m_dynarrayDtp) {
            m_dynarrayDtp = new AstDynArrayDType{
                fl, v3Global.rootp()->typeTablep()->findBitDType()->dtypep()};
            m_dynarrayDtp->dtypep(m_dynarrayDtp);
            v3Global.rootp()->typeTablep()->addTypesp(m_dynarrayDtp);
        }
        AstVar* const modeVarp = new AstVar{fl, VVarType::MODULETEMP, name, m_dynarrayDtp};
        modeVarp->lifetime(VLifetime::STATIC_EXPLICIT);
        // Note: user2p is set to classp here. V3Scope will later update varScopep
        // to point to the package scope when the variable is moved by V3Class.
        modeVarp->user2p(classp);
        classp->addMembersp(modeVarp);
        // Register so findStaticRandModeVarMember sees it through the already
        // scanned member cache
        m_memberMap.insert(classp, modeVarp);
        return modeVarp;
    }
    // Only compiler-generated recursive calls share a visited set. Each public
    // randomize() or inline call starts its own traversal, including calls from callbacks.
    void connectBasicVisits(AstNetlist* const netlistp) {
        if (m_basicVisitFamilies.empty()) return;
        AstCDType* const typep = new AstCDType{netlistp->fileline(), "std::set<const void*>"};
        v3Global.rootp()->typeTablep()->addTypesp(typep);
        std::map<AstNodeFTask*, AstVar*> formals;
        std::map<AstNodeFTask*, AstVar*> locals;
        const auto makeSet = [&](AstNodeFTask* const taskp, bool formal) {
            AstVar* const varp
                = new AstVar{taskp->fileline(), formal ? VVarType::MEMBER : VVarType::BLOCKTEMP,
                             "__VbasicVisited", typep};
            if (formal) varp->direction(VDirection::REF);
            varp->funcLocal(true);
            varp->lifetime(VLifetime::AUTOMATIC_EXPLICIT);
            taskp->addDeclsp(varp);
            return varp;
        };
        netlistp->foreach([&](AstFunc* const funcp) {
            const bool basic = funcp->name() == BASIC_RANDOMIZE_FUNC_NAME;
            if (!basic && funcp->name() != NESTED_SOLVE_FUNC_NAME) return;
            AstClass* const ownerp = VN_CAST(funcp->aboveLoopp(), Class);
            if (!ownerp || !m_basicVisitFamilies.count(ownerp->baseMostClassp())) return;
            AstVar* const setp = makeSet(funcp, true);
            formals.emplace(funcp, setp);
            if (!basic || !funcp->stmtsp() || !funcp->stmtsp()->nextp()) return;
            // Keep the unconditional success result when a second edge reaches the same object.
            AstNodeStmt* const bodyp
                = VN_AS(funcp->stmtsp()->nextp(), NodeStmt)->unlinkFrBackWithNext();
            AstCExpr* const firstp = new AstCExpr{funcp->fileline()};
            firstp->add(new AstVarRef{funcp->fileline(), setp, VAccess::READWRITE});
            firstp->add(".insert(this).second");
            firstp->dtypeSetBit();
            funcp->addStmtsp(new AstIf{funcp->fileline(), firstp, bodyp});
        });
        if (formals.empty()) return;
        netlistp->foreach([&](AstNodeFTask* const callerp) {
            callerp->foreach([&](AstNodeFTaskRef* const refp) {
                if (!formals.count(refp->taskp())) return;
                const auto it = formals.find(callerp);
                AstVar* setp = nullptr;
                if (it != formals.end()) {
                    setp = it->second;
                } else {
                    AstVar*& localp = locals[callerp];
                    if (!localp) localp = makeSet(callerp, false);
                    setp = localp;
                }
                FileLine* const fl = refp->fileline();
                refp->addArgsp(new AstArg{fl, "", new AstVarRef{fl, setp, VAccess::READWRITE}});
            });
        });
    }
    void createRandomizeClassVars(AstNetlist* const netlistp) {
        // Defer init to one emission per root with max descendant count;
        // super.new() runs Base ctor before Derived can resize the static array.
        ActiveSet nestedFamilies;
        std::map<AstClass*, uint32_t> rootStaticRandModeCount;
        netlistp->foreach([this, &rootStaticRandModeCount,
                           &nestedFamilies](AstClass* const classp) {
            bool hasChildren = false;
            bool hasConstraints = false;
            uint32_t randModeCount = 0;
            uint32_t staticRandModeCount = 0;
            std::map<string, uint32_t> instanceConstraintModes;
            uint32_t staticConstraintModeCount = 0;
            classp->foreachMember([&](AstClass*, AstNode* memberp) {
                // SystemVerilog only allows single inheritance, so we don't need to worry about
                // index overlap. If the index > 0, it's already been set.
                if (AstConstraint* const constrp = VN_CAST(memberp, Constraint)) {
                    hasConstraints = true;
                    if (m_modeVars.isNestedConstraint(constrp)) return;
                    RandomizeMode mode = {.asUQuad = constrp->user1()};
                    if (constrp->isStatic()) {
                        if (!mode.usesMode) return;
                        if (mode.index == 0) {
                            mode.index = staticConstraintModeCount++;
                        } else {
                            staticConstraintModeCount = mode.index + 1;
                        }
                    } else {
                        // foreachMember visits base declarations first. Each override shares
                        // the original declaration's mode, including when accessed via a base
                        // handle.
                        if (mode.usesMode) {
                            instanceConstraintModes.emplace(constrp->name(),
                                                            instanceConstraintModes.size());
                        }
                        const auto it = instanceConstraintModes.find(constrp->name());
                        if (it == instanceConstraintModes.end()) return;
                        mode.usesMode = true;
                        mode.index = it->second;
                    }
                    constrp->user1(mode.asUQuad);
                } else if (AstVar* const varp = VN_CAST(memberp, Var)) {
                    if (varp->rand().isRandomizable()) {
                        if (AstClass* const childp = handleClassp(varp)) {
                            hasChildren = true;
                            nestedFamilies.insert(childp->baseMostClassp());
                            m_basicVisitFamilies.insert(childp->baseMostClassp());
                            m_basicVisitFamilies.insert(classp->baseMostClassp());
                        }
                    }
                    RandomizeMode randMode = {.asUQuad = memberp->user1()};
                    if (!randMode.usesMode) return;
                    const bool isStaticVar = varp->lifetime().isStatic();
                    if (randMode.index == 0) {
                        if (isStaticVar) {
                            randMode.index = staticRandModeCount++;
                        } else {
                            randMode.index = randModeCount++;
                        }
                        memberp->user1(randMode.asUQuad);
                    } else {
                        if (isStaticVar) {
                            staticRandModeCount = randMode.index + 1;
                        } else {
                            randModeCount = randMode.index + 1;
                        }
                    }
                }
            });
            if (hasChildren) m_nestedCallbackClasses.insert(classp);
            // Classes are fixed during this pass. Index descendants once instead
            // of scanning the full design for each generated class method.
            for (const AstClassExtends* basep = classp->extendsp(); basep;
                 basep = basep->classp()->extendsp()) {
                m_subclasses[basep->classp()].push_back(classp);
                if (hasChildren) m_nestedCallbackClasses.insert(basep->classp());
                ++m_statDescendants;
            }
            // Also account for rand_mode indices from globalConstrained sub-objects.
            // When constraints from sub-objects are flattened into this class's constraint
            // setup functions, the generated code references this->__Vrandmode.at(index).
            // We must ensure this class's __Vrandmode is initialized to cover those indices.
            {
                std::function<void(AstClass*)> findSubObjRandModes = [&](AstClass* subClassp) {
                    subClassp->foreachMember([&](AstClass*, AstNode* subMemberp) {
                        if (AstVar* const subVarp = VN_CAST(subMemberp, Var)) {
                            const RandomizeMode rm = {.asUQuad = subVarp->user1()};
                            if (!rm.usesMode) return;
                            // Static rand vars index into their own class's static
                            // rand mode array, not into the outer __Vrandmode.
                            if (subVarp->lifetime().isStatic()) return;
                            const uint32_t needed = rm.index + 1;
                            if (needed > randModeCount) randModeCount = needed;
                        }
                    });
                };
                classp->foreachMember([&](AstClass*, AstVar* memberVarp) {
                    if (!memberVarp->globalConstrained()) return;
                    const AstNodeDType* const dtypep = memberVarp->dtypep()->skipRefp();
                    const AstClassRefDType* const classRefp = VN_CAST(dtypep, ClassRefDType);
                    if (!classRefp) return;
                    findSubObjRandModes(classRefp->classp());
                });
            }
            if (hasConstraints) m_solverp->prepareClass(classp);
            if (randModeCount > 0) {
                AstVar* const randModeVarp = getCreateRandModeVar(classp);
                makeModeInit(randModeVarp, classp, randModeCount);
            }
            if (!instanceConstraintModes.empty()) {
                AstVar* const constraintModeVarp = getCreateConstraintModeVar(classp);
                makeModeInit(constraintModeVarp, classp, instanceConstraintModes.size());
            }
            if (staticConstraintModeCount > 0) {
                AstVar* const staticConstraintModeVarp = getCreateStaticConstraintModeVar(classp);
                makeStaticModeInit(staticConstraintModeVarp, classp, staticConstraintModeCount);
            }
            if (staticRandModeCount > 0) {
                getCreateStaticRandModeVar(classp);
                AstClass* rootp = classp;
                while (AstClassExtends* const ep = rootp->extendsp()) rootp = ep->classp();
                uint32_t& slot = rootStaticRandModeCount[rootp];
                if (staticRandModeCount > slot) slot = staticRandModeCount;
            }
        });
        // A nested solve participates in its enclosing object's callback traversal.
        // Allocate its own entry point before lowering constraints or generating calls.
        netlistp->foreach([&](AstClass* const classp) {
            if (classp->user1() && nestedFamilies.count(classp->baseMostClassp())) {
                V3Randomize::newRandomizeFunc(m_memberMap, classp, NESTED_SOLVE_FUNC_NAME);
            }
        });
        for (const auto& kv : rootStaticRandModeCount) emitRootStaticModeInit(kv.first, kv.second);
    }
    void emitRootStaticModeInit(AstClass* const rootp, const uint32_t count) {
        AstVar* const staticRandModeVarp = m_modeVars.staticRandModeVarp(rootp);
        UASSERT_OBJ(staticRandModeVarp, rootp, "Root must have a static rand-mode var");
        makeStaticModeInit(staticRandModeVarp, rootp, count);
    }
    void makeModeInit(AstVar* modeVarp, AstClass* classp, uint32_t modeCount) {
        AstNodeModule* const modeVarModp = VN_AS(modeVarp->user2p(), NodeModule);
        FileLine* const fl = modeVarp->fileline();
        AstVar* const oldSizeVarp = new AstVar{
            fl, VVarType::BLOCKTEMP, m_uniqueNames.get("__VoldSize"), modeVarp->findUInt32DType()};
        oldSizeVarp->funcLocal(true);
        oldSizeVarp->lifetime(VLifetime::AUTOMATIC_EXPLICIT);
        AstCMethodHard* const oldSizep
            = new AstCMethodHard{fl, new AstVarRef{fl, modeVarModp, modeVarp, VAccess::READ},
                                 VCMethod::DYN_SIZE, nullptr};
        oldSizep->dtypeSetUInt32();
        AstCMethodHard* const dynarrayNewp
            = new AstCMethodHard{fl, new AstVarRef{fl, modeVarModp, modeVarp, VAccess::WRITE},
                                 VCMethod::DYN_RESIZE, new AstConst{fl, modeCount}};
        dynarrayNewp->dtypeSetVoid();
        AstNodeFTask* const ctorNewp = VN_AS(m_memberMap.findMember(classp, "new"), NodeFTask);
        UASSERT_OBJ(ctorNewp, classp, "No new() in class");
        // Preserve inherited modes set by super.new() and initialize only newly added entries.
        ctorNewp->addDeclsp(oldSizeVarp);
        AstNodeStmt* const initFirstp
            = new AstAssign{fl, new AstVarRef{fl, oldSizeVarp, VAccess::WRITE}, oldSizep};
        initFirstp->addNext(dynarrayNewp->makeStmt());
        initFirstp->addNext(makeModeSetLoop(
            fl, new AstVarRef{fl, modeVarModp, modeVarp, VAccess::WRITE}, new AstConst{fl, 1},
            true, new AstVarRef{fl, oldSizeVarp, VAccess::READ}));
        // Initialize this class's additional slots after the base constructor, which
        // sizes the shared mode array and may override inherited modes.
        for (AstNode* const stmtp : ctorNewp->stmtspList()) {
            const AstStmtExpr* const exprp = VN_CAST(stmtp, StmtExpr);
            if (exprp && VN_IS(exprp->exprp(), New)) {
                stmtp->addNextHere(initFirstp);
                return;
            }
        }
        ctorNewp->prependStmtsp(initFirstp);
    }
    void makeStaticModeInit(AstVar* modeVarp, AstClass* classp, uint32_t modeCount) {
        // For static constraint mode, we need lazy initialization since it's shared across
        // instances. Generate: if (size() == 0) { resize(N); set all to 1; }
        AstNodeModule* const modeVarModp = VN_AS(modeVarp->user2p(), NodeModule);
        FileLine* const fl = modeVarp->fileline();

        // Build the condition: size() == 0
        AstCMethodHard* const sizep
            = new AstCMethodHard{fl, new AstVarRef{fl, modeVarModp, modeVarp, VAccess::READ},
                                 VCMethod::DYN_SIZE, nullptr};
        sizep->dtypeSetUInt32();
        AstEq* const condp = new AstEq{fl, sizep, new AstConst{fl, 0}};

        // Build the then-block: resize and set all to 1
        AstCMethodHard* const dynarrayNewp
            = new AstCMethodHard{fl, new AstVarRef{fl, modeVarModp, modeVarp, VAccess::WRITE},
                                 VCMethod::DYN_RESIZE, new AstConst{fl, modeCount}};
        dynarrayNewp->dtypeSetVoid();
        AstNodeStmt* const thenStmtsp = dynarrayNewp->makeStmt();
        thenStmtsp->addNext(
            makeModeSetLoop(fl, new AstVarRef{fl, modeVarModp, modeVarp, VAccess::WRITE},
                            new AstConst{fl, 1}, true));

        // Build the if statement
        AstIf* const ifp = new AstIf{fl, condp, thenStmtsp};

        // Add to new() constructor
        AstNodeFTask* const newp = VN_AS(m_memberMap.findMember(classp, "new"), NodeFTask);
        UASSERT_OBJ(newp, classp, "No new() in class");
        newp->addStmtsp(ifp);
    }
    AstBegin* makeModeSetLoop(FileLine* const fl, AstNodeExpr* const lhsp, AstNodeExpr* const rhsp,
                              bool inTask, AstNodeExpr* const startp = nullptr) {
        AstVar* const iterVarp = new AstVar{fl, VVarType::BLOCKTEMP, "i", lhsp->findUInt32DType()};
        iterVarp->funcLocal(inTask);
        iterVarp->lifetime(VLifetime::AUTOMATIC_EXPLICIT);
        AstCMethodHard* const sizep = new AstCMethodHard{fl, lhsp, VCMethod::DYN_SIZE, nullptr};
        sizep->dtypeSetUInt32();
        AstDynArraySel* const setp = new AstDynArraySel{
            fl, lhsp->cloneTree(false), new AstVarRef{fl, iterVarp, VAccess::READ}};
        setp->dtypeSetUInt32();
        AstNodeStmt* const stmtsp = new AstAssign{fl, new AstVarRef{fl, iterVarp, VAccess::WRITE},
                                                  startp ? startp : new AstConst{fl, 0}};

        AstLoop* const loopp = new AstLoop{fl};
        stmtsp->addNext(loopp);
        loopp->addStmtsp(new AstLoopTest{
            fl, loopp, new AstLt{fl, new AstVarRef{fl, iterVarp, VAccess::READ}, sizep}});
        loopp->addStmtsp(new AstAssign{fl, setp, rhsp});
        loopp->addStmtsp(new AstAssign{
            fl, new AstVarRef{fl, iterVarp, VAccess::WRITE},
            new AstAdd{fl, new AstConst{fl, 1}, new AstVarRef{fl, iterVarp, VAccess::READ}}});
        AstBegin* const beginp = new AstBegin{fl, m_uniqueNames.get("__VrandBlock"), stmtsp, true};
        beginp->addDeclsp(iterVarp);
        return beginp;
    }
    void addTempVarsp(AstVar* varsp) {
        for (AstVar* const varp : VNList<AstVar>{varsp}) {
            if (m_ftaskp) {
                varp->funcLocal(true);
            } else {
                varp->varType(VVarType::MODULETEMP);
                varp->lifetime(VLifetime::STATIC_EXPLICIT);
            }
        }
        if (!m_ftaskp) {
            m_modp->addStmtsp(varsp);
        } else {
            m_ftaskp->prependDeclsp(varsp);
        }
    }
    AstNodeStmt* wrapIfRandMode(AstClass* classp, AstVar* const varp, AstNodeStmt* stmtp) {
        const RandomizeMode rmode = {.asUQuad = varp->user1()};
        AstVar* const modeVarp = varp->lifetime().isStatic() ? getStaticRandModeVar(classp)
                                                             : RandModeVars::randModeVarp(classp);
        return RandModeVars::wrapIfMode(rmode, modeVarp, stmtp);
    }
    AstVarRef* enumValueTabRefp(AstEnumDType* nodep) {
        // Return a reference to a constant table of the values of the given enum. The reference
        // is cached, so the table is built only once.
        if (nodep->user2p()) return VN_AS(nodep->user2p(), VarRef)->cloneTree(false);
        UINFO(9, "Construct enum value table " << nodep);
        AstNodeArrayDType* const vardtypep = new AstUnpackArrayDType{
            nodep->fileline(), nodep->dtypep(),
            new AstRange{nodep->fileline(), static_cast<int>(nodep->itemCount()) - 1, 0}};
        v3Global.rootp()->typeTablep()->addTypesp(vardtypep);
        AstConsArray* const consp = new AstConsArray{nodep->fileline(), vardtypep};
        UASSERT_OBJ(nodep->itemsp(), nodep, "Enum without items");
        uint64_t index = 0;
        for (AstEnumItem* const itemp : nodep->itemspList()) {
            AstConst* const vconstp = VN_AS(itemp->valuep(), Const);
            UASSERT_OBJ(vconstp, nodep, "Enum item without constified value");
            consp->valuep(index++, vconstp->cloneTree(false));
        }
        // Share identical tables via the constant pool
        AstVarRef* const refp = V3ConstPool::find(consp);
        VL_DO_DANGLING(consp->deleteTree(), consp);  // V3ConstPool::find clones it
        pushDeletep(refp);  // Deleted with the visitor - always cloned
        nodep->user2p(refp);
        return refp->cloneTree(false);
    }

    AstCDType* findVlRandCDType(FileLine* const fl, uint64_t items) {
        // For 8 items we need to have a 9 item LFSR so items is max count
        // width(items) = log2(items) + 1
        const std::string type = AstCDType::typeToHold(V3Number::log2bQuad(items) + 1);
        const std::string name = "VlRandC<" + type + ", " + cvtToStr(items) + "ULL>";
        // Create or reuse (to avoid duplicates) randomization object dtype
        const auto pair = m_randcDtypes.emplace(name, nullptr);
        if (pair.second) {
            AstCDType* const newp = new AstCDType{fl, name};
            v3Global.rootp()->typeTablep()->addTypesp(newp);
            pair.first->second = newp;
        }
        return pair.first->second;
    }

    AstVar* newRandcVarsp(AstVar* const varp, AstClass* const classp) {
        if (!varp->isRandC()) return nullptr;

        // Both the local graph walk and standalone randomize methods can visit
        // this field. Share its cycle state within each receiving class.
        const string name = m_modeVars.varNames.name(varp) + "__Vrandc";
        if (AstVar* const existingp = VN_CAST(m_memberMap.findMember(classp, name), Var)) {
            return existingp;
        }

        uint64_t items = 0;
        if (AstEnumDType* const enumDtp
            = VN_CAST(varp->dtypep()->skipRefToEnump(true), EnumDType)) {
            items = static_cast<uint64_t>(enumDtp->itemCount());
        } else if (AstBasicDType* const basicp = varp->dtypep()->skipRefp()->basicp()) {
            if (basicp->width() > 32) {
                // Real/chandle/string/event are rejected by type upstream already;
                // an over-width integral type isn't, so still needs its own message.
                if (!V3Error::errorCount()) {
                    varp->v3error("Maximum implemented width for randc is 32 bits, "
                                  << varp->prettyNameQ() << " is " << basicp->width() << " bits");
                }
                varp->rand(VRandAttr::RAND);
                return nullptr;
            }
            items = 1ULL << basicp->width();
        } else if (AstStructDType* const dtp = VN_CAST(varp->dtypep()->skipRefp(), StructDType)) {
            UASSERT_OBJ(!dtp->packed(), dtp, "skipRef should have hidden packed before got here");
            dtp->v3error("Unpacked structs shall not be declared as randc"
                         " (IEEE 1800-2023 18.4)");
            return nullptr;
        } else {
            // Only remaining possibility: an object handle, virtual interface,
            // or unpacked union declared randc -- checkRandTypeEligibility()
            // already rejected each of those with its own error, earlier in
            // this same pass, before newRandcVarsp() ever runs on this var.
            UASSERT_OBJ(V3Error::errorCount(), varp, "Unexpected randc variable dtype");
            return nullptr;
        }
        AstCDType* const newdtp = findVlRandCDType(varp->fileline(), items);
        AstVar* const newp = new AstVar{varp->fileline(), VVarType::MEMBER, name, newdtp};
        newp->isInternal(true);
        classp->addMembersp(newp);
        m_memberMap.insert(classp, newp);
        UINFO(9, "created " << varp);
        return newp;
    }
    AstForeachHeader* newArrayHeader(FileLine* fl, AstNodeDType* dtypep, AstNodeExpr* exprp,
                                     AstNodeExpr*& tempElementp) {
        AstNodeDType* tempDTypep = dtypep;
        AstVar* randLoopIndxp = nullptr;
        auto createLoopIndex = [&](AstNodeDType* tempDTypep) {
            if (VN_IS(tempDTypep, AssocArrayDType)) {
                return new AstVar{fl, VVarType::VAR, m_uniqueNames.get("__Vrandarr"),
                                  VN_AS(tempDTypep, AssocArrayDType)->keyDTypep()};
            }
            if (VN_IS(tempDTypep, WildcardArrayDType)) {
                return new AstVar{fl, VVarType::VAR, m_uniqueNames.get("__Vrandarr"),
                                  dtypep->findStringDType()};
            }
            return new AstVar{fl, VVarType::VAR, m_uniqueNames.get("__Vrandarr"),
                              dtypep->findBasicDType(VBasicDTypeKwd::UINT32)};
        };
        while (tempDTypep->isNonPackedArray()) {
            AstVar* const newRandLoopIndxp = createLoopIndex(tempDTypep);
            randLoopIndxp = AstNode::addNext(randLoopIndxp, newRandLoopIndxp);
            AstNodeExpr* const tempExprp = tempElementp ? tempElementp : exprp;
            AstVarRef* const tempRefp = new AstVarRef{fl, newRandLoopIndxp, VAccess::READ};
            if (VN_IS(tempDTypep, DynArrayDType)) {
                tempElementp = new AstDynArraySel{fl, tempExprp, tempRefp};
            } else if (VN_IS(tempDTypep, UnpackArrayDType)) {
                AstNodeArrayDType* const aryDTypep = VN_CAST(tempDTypep, NodeArrayDType);
                // Adjust the bitp to ensure it covers all possible indices
                tempElementp = new AstArraySel{
                    fl, tempExprp,
                    new AstSel{
                        fl,
                        new AstSub{fl, tempRefp,
                                   new AstConst{fl, static_cast<uint32_t>(aryDTypep->lo())}},
                        new AstConst{fl, 0}, V3Number::log2b(aryDTypep->elementsConst() - 1) + 1}};
            } else if (VN_IS(tempDTypep, AssocArrayDType)) {
                tempElementp = new AstAssocSel{fl, tempExprp, tempRefp};
            } else if (VN_IS(tempDTypep, WildcardArrayDType)) {
                tempElementp = new AstWildcardSel{fl, tempExprp, tempRefp};
            } else if (VN_IS(tempDTypep, QueueDType)) {
                tempElementp = new AstQueueSel{fl, tempExprp, tempRefp};
            }
            tempDTypep = tempDTypep->virtRefDTypep();
        }

        // Iterating only reads the array, the elements are written through tempElementp
        AstNodeExpr* const arrayp = exprp->cloneTree(false);
        arrayp->foreach([](AstVarRef* refp) { refp->access(VAccess::READ); });
        return new AstForeachHeader{fl, arrayp, randLoopIndxp};
    }
    AstNodeStmt* createArrayForeachLoop(FileLine* fl, AstNodeDType* dtypep, AstNodeExpr* exprp,
                                        AstVar* outputVarp) {
        AstNodeExpr* tempElementp = nullptr;
        AstForeachHeader* const headerp = newArrayHeader(fl, dtypep, exprp, tempElementp);
        AstNodeStmt* const randStmtsp = newRandStmtsp(fl, tempElementp, nullptr, outputVarp);
        // TODO: we should just not clone in 'newRandStmtsp' if not necessary
        if (!tempElementp->backp()) VL_DO_DANGLING(pushDeletep(tempElementp), tempElementp);
        return new AstForeach{fl, headerp, randStmtsp};
    }
    AstNodeStmt* visitRandHandleOnce(AstFunc* const funcp, AstNodeExpr* const receiverp,
                                     AstClass* const classp, AstNodeStmt* const callp) {
        FileLine* const fl = receiverp->fileline();
        AstClass* const basep = classp->baseMostClassp();
        AstVar*& seenp = m_visitedHandleVars[{funcp, basep}];
        if (!seenp) {
            AstClassRefDType* const keyp = new AstClassRefDType{fl, basep, nullptr};
            keyp->classOrPackagep(basep);
            v3Global.rootp()->typeTablep()->addTypesp(keyp);
            AstAssocArrayDType* const typep
                = new AstAssocArrayDType{fl, v3Global.rootp()->typeTablep()->findBitDType(), keyp};
            typep->dtypep(typep);
            v3Global.rootp()->typeTablep()->addTypesp(typep);
            seenp
                = new AstVar{fl, VVarType::BLOCKTEMP, m_uniqueNames.get("__VrandVisited"), typep};
            seenp->funcLocal(true);
            seenp->lifetime(VLifetime::AUTOMATIC_EXPLICIT);
            funcp->addDeclsp(seenp);
            // A scalar handle solved by its owner already has its own basic traversal.
            // Reserve its object before any aliased array element can call randomize().
            AstClass* const ownerp = VN_AS(funcp->aboveLoopp(), Class);
            ownerp->foreachMember([&](AstClass* declp, AstVar* varp) {
                if (!varp->rand().isRandomizable() || !varp->globalConstrained()) return;
                const AstClassRefDType* const refp
                    = VN_CAST(varp->dtypep()->skipRefp(), ClassRefDType);
                if (!refp || refp->classp()->baseMostClassp() != basep) return;
                AstVarRef* const handlep = new AstVarRef{fl, declp, varp, VAccess::READ};
                AstAssocSel* const slotp = new AstAssocSel{
                    fl, new AstVarRef{fl, seenp, VAccess::WRITE}, handlep->cloneTree(false)};
                AstIf* const reservep
                    = new AstIf{fl, new AstNeq{fl, handlep, new AstConst{fl, AstConst::Null{}}},
                                new AstAssign{fl, slotp, new AstConst{fl, AstConst::BitTrue{}}}};
                funcp->addStmtsp(wrapIfRandMode(ownerp, varp, reservep));
            });
        }
        // The randomize call may write through the receiver. The map only reads its key.
        AstNodeExpr* const keyp = receiverp->cloneTree(false);
        keyp->foreach([](AstNodeVarRef* refp) { refp->access(VAccess::READ); });
        keyp->foreach([](AstMemberRef* refp) { refp->access(VAccess::READ); });
        AstCMethodHard* const existsp
            = new AstCMethodHard{fl, new AstVarRef{fl, seenp, VAccess::READ},
                                 VCMethod::ASSOC_EXISTS, keyp->cloneTree(false)};
        existsp->dtypeSetBit();
        AstAssocSel* const slotp
            = new AstAssocSel{fl, new AstVarRef{fl, seenp, VAccess::WRITE}, keyp};
        AstNodeStmt* const markp = new AstAssign{fl, slotp, new AstConst{fl, AstConst::BitTrue{}}};
        markp->addNext(callp);
        return new AstIf{fl, new AstNot{fl, existsp}, markp};
    }
    template <typename T_Func>
    AstNodeStmt* randomizeStructMembers(AstNodeExpr* exprp, const AstStructDType* dtypep,
                                        const T_Func& randomize) {
        AstNodeStmt* stmtsp = nullptr;
        for (AstMemberDType* const memberp : dtypep->memberspList()) {
            // IEEE 1800-2023 18.4: only declared random members participate.
            if (!memberp->rand().isRandomizable()) continue;
            auto* const selp
                = new AstStructSel{exprp->fileline(), exprp->cloneTree(false), memberp};
            stmtsp = AstNode::addNextNull(stmtsp, randomize(selp));
            if (!selp->backp()) pushDeletep(selp);
        }
        return stmtsp;
    }

    AstNodeStmt* newBasicStdStmtsp(AstNodeExpr* exprp, AstVar* stdrandp, AstVar* resultp) {
        FileLine* const fl = exprp->fileline();
        AstNodeDType* const dtypep = exprp->dtypep()->skipRefToEnump();
        AstNodeDType* leafp = dtypep;
        while (leafp->isNonPackedArray()) leafp = leafp->subDTypep()->skipRefToEnump();
        if (const auto* const structp = VN_CAST(leafp, StructDType)) {
            if (!structp->packed()) {
                auto randomize = [&](AstNodeExpr* fieldp) {
                    return newBasicStdStmtsp(fieldp, stdrandp, resultp);
                };
                if (leafp == dtypep) return randomizeStructMembers(exprp, structp, randomize);
                AstNodeExpr* elementp = nullptr;
                AstForeachHeader* const headerp = newArrayHeader(fl, dtypep, exprp, elementp);
                AstNodeStmt* const bodyp = randomizeStructMembers(elementp, structp, randomize);
                if (!elementp->backp()) pushDeletep(elementp);
                return new AstForeach{fl, headerp, bodyp};
            }
        }
        // The runtime handles integral elements and iterates their unpacked dimensions.
        auto* const callp
            = new AstCMethodHard{fl, new AstVarRef{fl, stdrandp, VAccess::READWRITE},
                                 VCMethod::RANDOMIZER_BASIC_STD_RANDOMIZATION, exprp};
        callp->addPinsp(
            new AstConst{fl, AstConst::Unsized64{}, static_cast<uint64_t>(leafp->width())});
        if (AstEnumDType* const enump = VN_CAST(leafp, EnumDType)) {
            callp->addPinsp(enumValueTabRefp(enump));
        }
        callp->dtypeSetBit();
        return new AstAssign{fl, new AstVarRef{fl, resultp, VAccess::WRITE},
                             new AstAnd{fl, new AstVarRef{fl, resultp, VAccess::READ}, callp}};
    }

    AstNodeStmt* newRandStmtsp(FileLine* fl, AstNodeExpr* exprp, AstVar* randcVarp,
                               AstVar* const outputVarp, int offset = 0,
                               AstMemberDType* memberp = nullptr) {
        AstNodeDType* const memberDtp
            = memberp ? memberp->subDTypep()->skipRefp() : exprp->dtypep()->skipRefp();
        if (const auto* const structDtp = VN_CAST(memberDtp, StructDType)) {
            if (!structDtp->packed()) {
                return randomizeStructMembers(exprp, structDtp, [&](AstNodeExpr* fieldp) {
                    return newRandStmtsp(fl, fieldp, nullptr, outputVarp);
                });
            }
            AstNodeStmt* stmtsp = nullptr;
            offset += memberp ? memberp->lsb() : 0;
            for (AstMemberDType* const smemberp : structDtp->memberspList()) {
                AstNodeStmt* const randp
                    = newRandStmtsp(fl, stmtsp ? exprp->cloneTree(false) : exprp, nullptr,
                                    outputVarp, offset, smemberp);
                stmtsp = AstNode::addNextNull(stmtsp, randp);
            }
            return stmtsp;
        } else if (const auto* const unionDtp = VN_CAST(memberDtp, UnionDType)) {
            // Illegal for rand/randc, rejected by type upstream for every such
            // case; nothing valid to build a randomize statement for here.
            if (!unionDtp->packed()) return nullptr;
            AstMemberDType* const firstMemberp = unionDtp->membersp();
            return newRandStmtsp(fl, exprp, nullptr, outputVarp, offset, firstMemberp);
        } else if (const AstClassRefDType* const classRefDtp = VN_CAST(memberDtp, ClassRefDType)) {
            AstFunc* const memberFuncp
                = V3Randomize::newRandomizeFunc(m_memberMap, classRefDtp->classp());
            AstMethodCall* const callp = new AstMethodCall{fl, exprp, "randomize"};
            callp->taskp(memberFuncp);
            callp->dtypeFrom(memberFuncp);
            AstAssign* const assignp = new AstAssign{
                fl, new AstVarRef{fl, outputVarp, VAccess::WRITE},
                new AstAnd{fl, new AstVarRef{fl, outputVarp, VAccess::READ}, callp}};
            AstIf* const ifp = new AstIf{
                fl, new AstNeq{fl, exprp->cloneTree(false), new AstConst{fl, AstConst::Null{}}},
                visitRandHandleOnce(VN_AS(outputVarp->aboveLoopp(), Func), exprp,
                                    classRefDtp->classp(), assignp)};
            AstVar* varp = nullptr;
            exprp->exists([&](const AstVarRef* varrefp) {
                if (varrefp->access().isWriteOrRW()) varp = varrefp->varp();
                return varp != nullptr;
            });
            if (!varp) return ifp;
            // The owning randomization walks this property for pre/post callbacks.
            if (handleClassp(varp)) {
                // As with a scalar handle, the enclosing solver owns constrained
                // elements. A second solve would advance their cycles and overwrite
                // the snapshot used if the enclosing constraints conflict.
                AstFunc* const solvep
                    = varp->globalConstrained()
                          ? V3Randomize::newRandomizeFunc(m_memberMap, classRefDtp->classp(),
                                                          BASIC_RANDOMIZE_FUNC_NAME)
                          : V3Randomize::findClassSolve(m_memberMap, classRefDtp->classp());
                callp->name(solvep->name());
                callp->taskp(solvep);
            }
            return wrapIfRandMode(VN_AS(m_modp, Class), varp, ifp);
        } else if (AstDynArrayDType* const dynarrayDtp = VN_CAST(memberDtp, DynArrayDType)) {
            return createArrayForeachLoop(fl, dynarrayDtp, exprp, outputVarp);
        } else if (AstQueueDType* const queueDtp = VN_CAST(memberDtp, QueueDType)) {
            return createArrayForeachLoop(fl, queueDtp, exprp, outputVarp);
        } else if (AstUnpackArrayDType* const unpackarrayDtp
                   = VN_CAST(memberDtp, UnpackArrayDType)) {
            return createArrayForeachLoop(fl, unpackarrayDtp, exprp, outputVarp);
        } else if (AstAssocArrayDType* const assocarrayDtp = VN_CAST(memberDtp, AssocArrayDType)) {
            return createArrayForeachLoop(fl, assocarrayDtp, exprp, outputVarp);
        } else if (AstWildcardArrayDType* const wildDtp = VN_CAST(memberDtp, WildcardArrayDType)) {
            return createArrayForeachLoop(fl, wildDtp, exprp, outputVarp);
        } else {
            AstNodeExpr* valp;
            AstNodeDType* const dtypep = memberp ? memberp->subDTypep() : exprp->dtypep();
            if (AstEnumDType* const enumDtp = VN_CAST(dtypep->skipRefToEnump(true), EnumDType)) {
                AstVarRef* const tabRefp = enumValueTabRefp(enumDtp);
                AstNodeExpr* const randp
                    = newRandValue(fl, randcVarp, exprp->findBasicDType(VBasicDTypeKwd::UINT32));
                AstNodeExpr* const moddivp = new AstModDiv{
                    fl, randp, new AstConst{fl, static_cast<uint32_t>(enumDtp->itemCount())}};
                // The remainder indexes the table; its element carries the enum type.
                moddivp->dtypeFrom(randp);
                valp = new AstArraySel{fl, tabRefp, moddivp};
            } else {
                valp
                    = newRandValue(fl, randcVarp, (memberp ? memberp->dtypep() : exprp->dtypep()));
            }
            AstAssign* assignp
                = new AstAssign{fl,
                                new AstSel{fl, exprp, offset + (memberp ? memberp->lsb() : 0),
                                           memberp ? memberp->width() : exprp->width()},
                                valp};
            AstVar* varp = nullptr;
            exprp->exists([&](const AstVarRef* varrefp) {
                if (varrefp->access().isWriteOrRW()) varp = varrefp->varp();
                return varp != nullptr;
            });
            return wrapIfRandMode(VN_AS(m_modp, Class), varp, assignp);
        }
    }
    AstNodeExpr* newRandValue(FileLine* const fl, AstVar* const randcVarp,
                              AstNodeDType* const dtypep) {
        if (randcVarp) {
            AstCExpr* const cexprp = new AstCExpr{fl};
            cexprp->add(new AstVarRef{fl, randcVarp, VAccess::READWRITE});
            cexprp->add(".randomize(__Vm_rng)");
            cexprp->dtypep(dtypep);
            return cexprp;
        }

        return new AstRandRNG{
            fl, dtypep->skipRefp()->isFourstate()
                    ? dtypep->findBitDType(dtypep->width(), dtypep->widthMin(), dtypep->numeric())
                    : dtypep};
    }
    // Find pre_randomize/post_randomize task in class hierarchy (walks extendsp chain)
    AstTask* findPrePostTask(AstClass* classp, const string& name) {
        for (AstClass* cp = classp; cp; cp = cp->extendsp() ? cp->extendsp()->classp() : nullptr) {
            if (AstTask* const taskp = VN_CAST(m_memberMap.findMember(cp, name), Task)) {
                return taskp;
            }
        }
        return nullptr;
    }
    AstNodeStmt* newPrePostCall(AstClass* const classp, const string& name) {
        if (AstTask* const userFuncp = findPrePostTask(classp, name)) {
            AstTaskRef* const callp = new AstTaskRef{userFuncp->fileline(), userFuncp};
            return callp->makeStmt();
        }
        return nullptr;
    }
    void addPrePostCall(AstClass* const classp, AstNodeFTask* const funcp, const string& name) {
        funcp->addStmtsp(newPrePostCall(classp, name));
    }
    // Add post_randomize statements, run only when randomize() succeeded
    void addPostRandomizeStmts(AstFunc* const randomizeFuncp, AstNodeStmt* const stmtsp) {
        if (!stmtsp) return;
        FileLine* const fl = stmtsp->fileline();
        randomizeFuncp->addStmtsp(
            new AstIf{fl, new AstVarRef{fl, randomizeFuncp->fvarp(), VAccess::READ}, stmtsp});
    }
    // Per-class virtual wrapper that invokes the class's effective
    // pre_randomize/post_randomize. IEEE 1800-2023 18.6.2: pre_randomize and
    // post_randomize "appear to behave as virtual methods" because randomize()
    // is virtual. The inline `randomize() with` path builds a non-virtual
    // function on the static handle type, so it dispatches pre/post through
    // this wrapper to reach the dynamic type's override.
    AstTask* getCreatePrePostCallback(AstClass* const classp, const string& which) {
        const string name = "__V" + which;
        if (AstTask* const existingp = VN_CAST(m_memberMap.findMember(classp, name), Task)) {
            return existingp;
        }
        AstTask* const taskp = new AstTask{classp->fileline(), name};
        taskp->classMethod(true);
        taskp->isVirtual(classp->isExtended());
        classp->addMembersp(taskp);
        m_memberMap.insert(classp, taskp);
        addPrePostCall(classp, taskp, which);
        return taskp;
    }
    // Build the virtual pre/post wrappers across classp's whole hierarchy so a
    // `randomize() with` through a base handle dispatches to a derived
    // override. Returns whether a pre/post wrapper exists anywhere in the
    // hierarchy (cached per static handle type).
    std::pair<bool, bool> buildPrePostVirtualWrappers(AstClass* const classp) {
        const auto cachedIt = m_prePostWrap.find(classp);
        if (cachedIt != m_prePostWrap.end()) return cachedIt->second;
        std::vector<AstClass*> hierp{classp};
        const auto subclassesIt = m_subclasses.find(classp);
        if (subclassesIt != m_subclasses.end()) {
            hierp.insert(hierp.end(), subclassesIt->second.begin(), subclassesIt->second.end());
        }
        bool hasPre = false;
        bool hasPost = false;
        for (AstClass* const cp : hierp) {
            if (findPrePostTask(cp, "pre_randomize")) {
                getCreatePrePostCallback(cp, "pre_randomize");
                hasPre = true;
            }
            if (findPrePostTask(cp, "post_randomize")) {
                getCreatePrePostCallback(cp, "post_randomize");
                hasPost = true;
            }
        }
        // Ensure the static handle type owns the slot whenever a subclass
        // overrides, so the virtual call resolves on a base handle.
        if (hasPre) getCreatePrePostCallback(classp, "pre_randomize");
        if (hasPost) getCreatePrePostCallback(classp, "post_randomize");
        const std::pair<bool, bool> result{hasPre, hasPost};
        m_prePostWrap.emplace(classp, result);
        return result;
    }
    AstNodeStmt* newVirtualPrePostCall(AstClass* const classp, const string& which) {
        FileLine* const fl = classp->fileline();
        AstTask* const wrapperp = getCreatePrePostCallback(classp, which);
        AstClassRefDType* const refDTypep = new AstClassRefDType{fl, classp, nullptr};
        v3Global.rootp()->typeTablep()->addTypesp(refDTypep);
        AstMethodCall* const callp
            = new AstMethodCall{fl, new AstThisRef{fl, refDTypep}, wrapperp->name(), nullptr};
        callp->taskp(wrapperp);
        callp->dtypeSetVoid();
        return callp->makeStmt();
    }
    void addVirtualPrePostCall(AstFunc* const randomizeFuncp, AstClass* const classp,
                               const string& which) {
        randomizeFuncp->addStmtsp(newVirtualPrePostCall(classp, which));
    }
    // True if this class owns a global constraint: a member-select chain rooted
    // at a rand class-typed handle reaching into a sub-object, or a random static
    // member of another class (V3Width turns a member select of a static into a VarRef).
    bool classOwnsGlobalConstraint(const AstClass* classp) const {
        return classp->existsMember([&](const AstClass*, const AstConstraint* constrp) {
            bool owns = false;
            constrp->foreach([&](const AstNodeExpr* exprp) {
                if (const AstVarRef* const refp = VN_CAST(exprp, VarRef)) {
                    if (refp->user1() && foreignStaticClassp(classp, refp->varp())) owns = true;
                } else if (const AstMemberRef* const memberRefp = VN_CAST(exprp, MemberRef)) {
                    const AstNode* const rootp
                        = const_cast<AstMemberRef*>(memberRefp)->baseFromp(true);
                    // Owns a sub-object constraint if the root is a class handle, or
                    // an array/assoc/queue/unpacked array of class handles.
                    const AstVarRef* const refp = VN_CAST(rootp, VarRef);
                    if (refp && handleClassp(refp->varp())) owns = true;
                }
            });
            return owns;
        });
    }
    static AstVar* newVisitedArg(AstTask* taskp) {
        FileLine* const fl = taskp->fileline();
        AstCDType* const dtypep = new AstCDType{fl, "std::set<const void*>"};
        v3Global.rootp()->typeTablep()->addTypesp(dtypep);
        AstVar* const visitedp = new AstVar{fl, VVarType::MEMBER, "__Vvisited", dtypep};
        visitedp->direction(VDirection::REF);
        visitedp->funcLocal(true);
        visitedp->lifetime(VLifetime::AUTOMATIC_EXPLICIT);
        taskp->addDeclsp(visitedp);
        return visitedp;
    }

    AstNodeStmt* visitObjectOnce(AstNodeExpr* receiverp, AstVar* visitedp, AstNodeStmt* bodyp) {
        FileLine* const fl = receiverp->fileline();
        AstCExpr* const firstp = new AstCExpr{fl};
        firstp->add(new AstVarRef{fl, visitedp, VAccess::READWRITE});
        firstp->add(".insert(");
        firstp->add(receiverp->cloneTree(false));
        firstp->add(".operator->()).second");
        firstp->dtypeSetBit();
        AstNodeExpr* const nonnullp
            = new AstNeq{fl, receiverp, new AstConst{fl, AstConst::Null{}}};
        return new AstIf{fl, new AstLogAnd{fl, nonnullp, firstp}, bodyp};
    }

    // Carry the visited set with this invocation, including through nested callbacks.
    AstTask* getCreateNestedCallbackTask(AstClass* classp, const string& suffix) {
        const string name = "__VrandCb_" + suffix;
        if (AstTask* const taskp = VN_CAST(m_memberMap.findMember(classp, name), Task))
            return taskp;
        FileLine* const fl = classp->fileline();
        AstTask* const taskp = new AstTask{fl, name};
        taskp->classMethod(true);
        taskp->recursive(true);  // Rand handles can form cycles through a dynamic subtype.
        taskp->isVirtual(classp->isExtended());
        newVisitedArg(taskp);
        classp->addMembersp(taskp);
        m_memberMap.insert(classp, taskp);
        return taskp;
    }

    AstNodeStmt* newNestedCallbackCall(AstFunc* funcp, AstTask* taskp) {
        if (!taskp->stmtsp() && !taskp->isVirtual()) return nullptr;
        FileLine* const fl = taskp->fileline();
        AstVar* const visitedp = new AstVar{fl, VVarType::BLOCKTEMP, taskp->name() + "_visited",
                                            VN_AS(taskp->declsp(), Var)->dtypep()};
        visitedp->funcLocal(true);
        visitedp->lifetime(VLifetime::AUTOMATIC_EXPLICIT);
        funcp->addDeclsp(visitedp);
        AstCStmt* const startp = new AstCStmt{fl};
        startp->add(new AstVarRef{fl, visitedp, VAccess::READWRITE});
        startp->add(".insert(this);");
        AstArg* const argp = new AstArg{fl, "", new AstVarRef{fl, visitedp, VAccess::READWRITE}};
        startp->addNextHere((new AstTaskRef{fl, taskp, argp})->makeStmt());
        return startp;
    }

    void populateNestedCallbackTask(AstTask* callbackTaskp, AstClass* classp,
                                    const string& cbName) {
        FileLine* const fl = classp->fileline();
        AstVar* const visitedp = VN_AS(callbackTaskp->declsp(), Var);
        classp->foreachMember([&](AstClass* ownerClassp, AstVar* memberVarp) {
            if (!memberVarp->rand().isRandomizable() || m_modeVars.isReceiverList(memberVarp))
                return;
            AstClass* const memberClassp = handleClassp(memberVarp);
            if (!memberClassp) return;
            if (memberClassp != classp && memberClassp->user1()) {
                iterate(memberClassp);
                m_solverp->startClass(classp);
            }
            AstTask* userp = findPrePostTask(memberClassp, cbName);
            if (memberClassp->isExtended()) {
                const auto wrappers = buildPrePostVirtualWrappers(memberClassp);
                if (cbName == "pre_randomize" ? wrappers.first : wrappers.second) {
                    userp = getCreatePrePostCallback(memberClassp, cbName);
                }
            }
            AstTask* const nestedp
                = m_nestedCallbackClasses.count(memberClassp)
                      ? getCreateNestedCallbackTask(memberClassp,
                                                    cbName == "pre_randomize" ? "pre" : "post")
                      : nullptr;
            if (!userp && !nestedp) return;
            AstNodeExpr* receiverp = new AstVarRef{fl, ownerClassp, memberVarp, VAccess::READ};
            AstForeachHeader* headerp = nullptr;
            if (!VN_IS(receiverp->dtypep()->skipRefp(), ClassRefDType)) {
                AstNodeExpr* elementp = nullptr;
                headerp = newArrayHeader(fl, receiverp->dtypep()->skipRefp(), receiverp, elementp);
                receiverp = elementp;
            }
            AstNodeStmt* bodyp = nullptr;
            if (userp) {
                AstMethodCall* const callp
                    = new AstMethodCall{fl, receiverp->cloneTree(false), userp->name()};
                callp->taskp(userp);
                callp->dtypeSetVoid();
                bodyp = callp->makeStmt();
            }
            if (nestedp) {
                AstArg* const argp
                    = new AstArg{fl, "", new AstVarRef{fl, visitedp, VAccess::READWRITE}};
                AstMethodCall* const callp
                    = new AstMethodCall{fl, receiverp->cloneTree(false), nestedp->name(), argp};
                callp->taskp(nestedp);
                callp->dtypeSetVoid();
                bodyp = AstNode::addNextNull(bodyp, callp->makeStmt());
            }
            bodyp = visitObjectOnce(receiverp, visitedp, bodyp);
            if (headerp) bodyp = new AstForeach{fl, headerp, bodyp};
            callbackTaskp->addStmtsp(wrapIfRandMode(classp, memberVarp, bodyp));
        });
    }
    static bool needsArraySnapshot(AstNodeDType* dtypep) {
        dtypep = dtypep->skipRefp();
        while (VN_IS(dtypep, UnpackArrayDType)) dtypep = dtypep->subDTypep()->skipRefp();
        return dtypep->isNonPackedArray();
    }
    void findSnapshotClasses(AstNetlist* rootp) {
        std::unordered_multimap<AstClass*, AstClass*> users;
        std::vector<AstClass*> work;
        rootp->foreach([&](AstClass* classp) {
            // The virtual snapshot task must have the same signature in every override.
            if (const AstClassExtends* const extp = classp->extendsp()) {
                users.emplace(classp, extp->classp());
                users.emplace(extp->classp(), classp);
            }
            for (AstNode* const declp : classp->memberspList()) {
                const AstVar* const varp = VN_CAST(declp, Var);
                if (!varp || !varp->rand().isRandomizable() || m_modeVars.isReceiverList(varp))
                    continue;
                AstNodeDType* dtypep = varp->dtypep()->skipRefp();
                if (needsArraySnapshot(dtypep)) work.push_back(classp);
                while (dtypep->isNonPackedArray()) dtypep = dtypep->subDTypep()->skipRefp();
                if (const AstClassRefDType* const refp = VN_CAST(dtypep, ClassRefDType)) {
                    m_snapshotGraphFamilies.insert(classp->baseMostClassp());
                    users.emplace(refp->classp(), classp);
                }
            }
        });
        while (!work.empty()) {
            AstClass* const classp = work.back();
            work.pop_back();
            if (!m_arraySnapshotClasses.insert(classp).second) continue;
            const auto range = users.equal_range(classp);
            for (auto it = range.first; it != range.second; ++it) work.push_back(it->second);
        }
    }
    AstVar* newArraySnapshot(AstNodeFTask* taskp, bool argument) {
        FileLine* const fl = taskp->fileline();
        if (!m_arraySnapshotDTypep) {
            m_arraySnapshotDTypep = new AstCDType{fl, "VlRandArraySnapshot"};
            v3Global.rootp()->typeTablep()->addTypesp(m_arraySnapshotDTypep);
        }
        AstVar* const varp = new AstVar{fl, argument ? VVarType::MEMBER : VVarType::BLOCKTEMP,
                                        "__Varrays", m_arraySnapshotDTypep};
        varp->lifetime(VLifetime::AUTOMATIC_EXPLICIT);
        varp->funcLocal(true);
        if (argument) varp->direction(VDirection::REF);
        taskp->addDeclsp(varp);
        return varp;
    }
    static AstNodeStmt* saveArray(AstClass* ownerp, AstVar* varp, AstVar* restorep,
                                  AstVar* arraysp) {
        FileLine* const fl = varp->fileline();
        AstCStmt* const savep = new AstCStmt{fl};
        savep->add(new AstVarRef{fl, arraysp, VAccess::READWRITE});
        savep->add(".save(this, ");
        savep->add(new AstVarRef{fl, ownerp, varp, VAccess::READWRITE});
        savep->add(");");
        return new AstIf{fl, new AstLogNot{fl, new AstVarRef{fl, restorep, VAccess::READ}}, savep};
    }
    static void finishArrays(AstFunc* funcp, AstVar* arraysp) {
        if (!arraysp) return;
        FileLine* const fl = funcp->fileline();
        AstCStmt* const finishp = new AstCStmt{fl};
        finishp->add(new AstVarRef{fl, arraysp, VAccess::READWRITE});
        finishp->add(".finish(");
        finishp->add(new AstVarRef{fl, funcp->fvarp(), VAccess::READ});
        finishp->add(");");
        funcp->addStmtsp(finishp);
    }
    // Get or create __VrandSnapshot(__Vrestore): saves the rand members to shadow members, or
    // restores them when __Vrestore is set. A failed randomize() keeps the previous values
    // (IEEE 1800-2023 18.6.3).
    AstTask* getCreateSnapshotTask(AstClass* const classp) {
        const string name = "__VrandSnapshot";
        if (AstTask* const taskp = VN_CAST(m_memberMap.findMember(classp, name), Task)) {
            return taskp;
        }
        FileLine* const fl = classp->fileline();
        AstTask* const taskp = new AstTask{fl, name};
        taskp->classMethod(true);
        taskp->recursive(true);  // Rand handles can form cycles through a dynamic subtype.
        taskp->isVirtual(classp->isExtended());
        classp->addMembersp(taskp);
        m_memberMap.insert(classp, taskp);
        AstVar* const restorep
            = new AstVar{fl, VVarType::MEMBER, "__Vrestore", VFlagBitPacked{}, 1};
        restorep->lifetime(VLifetime::AUTOMATIC_EXPLICIT);
        restorep->funcLocal(true);
        restorep->direction(VDirection::INPUT);
        taskp->addDeclsp(restorep);
        // A virtual snapshot has one signature throughout its class hierarchy.
        AstVar* const visitedp = m_snapshotGraphFamilies.count(classp->baseMostClassp())
                                     ? newVisitedArg(taskp)
                                     : nullptr;
        AstVar* const arraysp
            = m_arraySnapshotClasses.count(classp) ? newArraySnapshot(taskp, true) : nullptr;
        classp->foreachMember([&](AstClass* ownerClassp, AstVar* memberVarp) {
            if (!memberVarp->rand().isRandomizable() || m_modeVars.isReceiverList(memberVarp))
                return;
            AstNodeStmt* snapshotp = nullptr;
            if (needsArraySnapshot(memberVarp->dtypep())) {
                snapshotp = saveArray(ownerClassp, memberVarp, restorep, arraysp);
            } else if (!VN_IS(memberVarp->dtypep()->skipRefp(), ClassRefDType)) {
                // Restore the containing array before traversing its original handles.
                AstVar* const savep = new AstVar{
                    fl, VVarType::MEMBER, "__Vsaved_" + m_modeVars.varNames.name(memberVarp),
                    memberVarp->dtypep()};
                classp->addMembersp(savep);
                snapshotp = new AstIf{
                    fl, new AstVarRef{fl, restorep, VAccess::READ},
                    new AstAssign{fl, new AstVarRef{fl, ownerClassp, memberVarp, VAccess::WRITE},
                                  new AstVarRef{fl, classp, savep, VAccess::READ}},
                    new AstAssign{fl, new AstVarRef{fl, classp, savep, VAccess::WRITE},
                                  new AstVarRef{fl, ownerClassp, memberVarp, VAccess::READ}}};
            }
            if (AstClass* const childp = handleClassp(memberVarp)) {
                AstTask* const nestedp = getCreateSnapshotTask(childp);
                AstNodeExpr* receiverp = new AstVarRef{fl, ownerClassp, memberVarp, VAccess::READ};
                AstForeachHeader* headerp = nullptr;
                if (!VN_IS(receiverp->dtypep()->skipRefp(), ClassRefDType)) {
                    AstNodeExpr* elementp = nullptr;
                    headerp
                        = newArrayHeader(fl, receiverp->dtypep()->skipRefp(), receiverp, elementp);
                    receiverp = elementp;
                }
                AstMethodCall* const callp = new AstMethodCall{
                    fl, receiverp->cloneTree(false), name,
                    new AstArg{fl, "", new AstVarRef{fl, restorep, VAccess::READ}}};
                if (m_snapshotGraphFamilies.count(childp->baseMostClassp())) {
                    callp->addArgsp(
                        new AstArg{fl, "", new AstVarRef{fl, visitedp, VAccess::READWRITE}});
                }
                if (m_arraySnapshotClasses.count(childp)) {
                    callp->addArgsp(
                        new AstArg{fl, "", new AstVarRef{fl, arraysp, VAccess::READWRITE}});
                }
                callp->taskp(nestedp);
                callp->dtypeSetVoid();
                AstNodeStmt* bodyp = visitObjectOnce(receiverp, visitedp, callp->makeStmt());
                if (headerp) bodyp = new AstForeach{fl, headerp, bodyp};
                snapshotp = AstNode::addNextNull(snapshotp, bodyp);
            }
            taskp->addStmtsp(wrapIfRandMode(classp, memberVarp, snapshotp));
        });
        // Override in subclasses, so the call saves the members of the dynamic type
        const auto subclassesIt = m_subclasses.find(classp);
        if (subclassesIt != m_subclasses.end()) {
            for (AstClass* const subp : subclassesIt->second) getCreateSnapshotTask(subp);
        }
        return taskp;
    }
    AstNodeStmt* newSnapshotCall(AstFunc* funcp, AstClass* const classp, bool restore,
                                 AstVar* arraysp) {
        FileLine* const fl = classp->fileline();
        AstTask* const taskp = getCreateSnapshotTask(classp);
        AstClassRefDType* const refDTypep = new AstClassRefDType{fl, classp, nullptr};
        v3Global.rootp()->typeTablep()->addTypesp(refDTypep);
        AstMethodCall* const callp = new AstMethodCall{
            fl, new AstThisRef{fl, refDTypep}, taskp->name(),
            new AstArg{fl, "", new AstConst{fl, AstConst::BitTrue{}, restore}}};
        AstCStmt* startp = nullptr;
        if (m_snapshotGraphFamilies.count(classp->baseMostClassp())) {
            AstVar* const visitedArgp = VN_AS(taskp->declsp()->nextp(), Var);
            AstVar* const visitedp = new AstVar{fl, VVarType::BLOCKTEMP,
                                                restore ? "__VrestoreVisited" : "__VsaveVisited",
                                                visitedArgp->dtypep()};
            visitedp->funcLocal(true);
            visitedp->lifetime(VLifetime::AUTOMATIC_EXPLICIT);
            funcp->addDeclsp(visitedp);
            callp->addArgsp(new AstArg{fl, "", new AstVarRef{fl, visitedp, VAccess::READWRITE}});
            startp = new AstCStmt{fl};
            startp->add(new AstVarRef{fl, visitedp, VAccess::READWRITE});
            startp->add(".insert(this);");
        }
        if (arraysp) {
            callp->addArgsp(new AstArg{fl, "", new AstVarRef{fl, arraysp, VAccess::READWRITE}});
        }
        callp->taskp(taskp);
        callp->dtypeSetVoid();
        return AstNode::addNextNull<AstNodeStmt>(startp, callp->makeStmt());
    }
    // A basic randomizer initializes its result to one. Nested randomizers may
    // write it again, including from inside a loop over class handles.
    static bool basicAlwaysSucceeds(const AstFunc* funcp) {
        const AstAssign* const initp = VN_CAST(funcp->stmtsp(), Assign);
        if (!initp || !initp->rhsp()->isOne()) return false;
        const AstVarRef* const resultp = VN_CAST(initp->lhsp(), VarRef);
        if (!resultp || resultp->varp() != funcp->fvarp()) return false;
        return !funcp->exists([&](const AstVarRef* refp) {
            return refp != resultp && refp->varp() == funcp->fvarp()
                   && refp->access().isWriteOrRW();
        });
    }
    // Restore the rand members when the solve failed
    void addFailedRandomizeStmts(AstFunc* const randomizeFuncp, AstClass* const classp,
                                 AstVar* arraysp) {
        FileLine* const fl = classp->fileline();
        randomizeFuncp->addStmtsp(new AstIf{
            fl, new AstLogNot{fl, new AstVarRef{fl, randomizeFuncp->fvarp(), VAccess::READ}},
            newSnapshotCall(randomizeFuncp, classp, true, arraysp)});
    }
    AstVar* getVarFromRef(AstNodeExpr* const exprp) {
        if (AstMemberRef* const memberRefp = VN_CAST(exprp, MemberRef)) {
            return memberRefp->varp();
        } else if (AstVarRef* const varrefp = VN_CAST(exprp, VarRef)) {
            return varrefp->varp();
        }
        exprp->v3fatalSrc("Not a MemberRef nor VarRef");
        return nullptr;  // LCOV_EXCL_LINE
    }
    // Build a reference to a rand_mode/constraint_mode dyn-array.
    // Static-mode vars live on the class package; V3Scope resolves the VarRef later.
    AstNodeExpr* makeModeVarRef(AstNodeExpr* const exprp, AstVar* const modeVarp,
                                const VAccess access) {
        if (modeVarp->lifetime().isStatic()) {
            return new AstVarRef{exprp->fileline(), VN_AS(modeVarp->user2p(), NodeModule),
                                 modeVarp, access};
        }
        if (AstMemberRef* const memberRefp = VN_CAST(exprp, MemberRef)) {
            AstMemberRef* const newMemberRefp = new AstMemberRef{
                exprp->fileline(), memberRefp->fromp()->cloneTree(false), modeVarp};
            newMemberRefp->access(access);
            // The handle leading to the mode array is only read
            newMemberRefp->foreach([](AstVarRef* varrefp) { varrefp->access(VAccess::READ); });
            return newMemberRefp;
        }
        UASSERT_OBJ(VN_IS(exprp, VarRef), exprp, "Should be a VarRef");
        return new AstVarRef{exprp->fileline(), VN_AS(modeVarp->user2p(), Class), modeVarp,
                             access};
    }
    AstNodeExpr* getFromp(AstNodeExpr* const exprp) {
        if (AstMemberRef* const memberRefp = VN_CAST(exprp, MemberRef)) {
            return memberRefp->fromp();
        } else if (AstMethodCall* const methodCallp = VN_CAST(exprp, MethodCall)) {
            return methodCallp->fromp();
        }
        return nullptr;
    }
    AstVar* makeTmpRandModeVar(AstNodeExpr* siblingExprp, AstVar* randModeVarp,
                               AstNode*& storeStmtspr, AstNodeStmt*& restoreStmtspr) {
        FileLine* const fl = randModeVarp->fileline();
        AstVar* const randModeTmpVarp = new AstVar{
            fl, VVarType::BLOCKTEMP, m_modeUniqueNames.get(randModeVarp), randModeVarp->dtypep()};
        randModeTmpVarp->funcLocal(m_ftaskp);
        randModeTmpVarp->lifetime(VLifetime::AUTOMATIC_EXPLICIT);
        storeStmtspr = AstNode::addNext(
            storeStmtspr,
            new AstAssign{fl, new AstVarRef{fl, randModeTmpVarp, VAccess::WRITE},
                          makeModeVarRef(siblingExprp, randModeVarp, VAccess::READ)});
        storeStmtspr = AstNode::addNext(
            storeStmtspr,
            makeModeSetLoop(fl, makeModeVarRef(siblingExprp, randModeVarp, VAccess::WRITE),
                            new AstConst{fl, 0}, m_ftaskp));
        restoreStmtspr = AstNode::addNext(
            restoreStmtspr,
            new AstAssign{fl, makeModeVarRef(siblingExprp, randModeVarp, VAccess::WRITE),
                          new AstVarRef{fl, randModeTmpVarp, VAccess::READ}});
        return randModeTmpVarp;
    }
    // Returns the common prefix of two hierarchical accesses, or nullptr if there is none
    // e.g. a.b.c and a.b.d -> a.b
    AstNodeExpr* sliceToCommonPrefix(AstNodeExpr* thisp, AstNodeExpr* otherp) {
        static std::vector<AstNodeExpr*> thisHier, otherHier;  // Keep around
                                                               // to avoid reallocations
        thisHier.clear();
        otherHier.clear();
        while (thisp) {
            thisHier.push_back(thisp);
            thisp = getFromp(thisp);
        }
        while (otherp) {
            otherHier.push_back(otherp);
            otherp = getFromp(otherp);
        }
        AstNodeExpr* commonp = nullptr;
        for (auto thisIt = thisHier.rbegin(), otherIt = otherHier.rbegin();
             thisIt != thisHier.rend() && otherIt != otherHier.rend(); ++thisIt, ++otherIt) {
            if ((*thisIt)->type() != (*otherIt)->type()) break;
            if (AstMemberRef* const memberRefp = VN_CAST(*thisIt, MemberRef)) {
                AstMemberRef* const otherMemberRefp = VN_AS(*otherIt, MemberRef);
                if (memberRefp->varp() == otherMemberRefp->varp()) {
                    commonp = memberRefp;
                    continue;
                }
            } else if (AstMethodCall* const thisMethodCallp = VN_CAST(*thisIt, MethodCall)) {
                AstMethodCall* const otherMethodCallp = VN_AS(*otherIt, MethodCall);
                if (thisMethodCallp->taskp() == otherMethodCallp->taskp()) {
                    commonp = thisMethodCallp;
                    continue;
                }
            } else if (AstVarRef* const firstVarRefp = VN_CAST(*thisIt, VarRef)) {
                AstVarRef* const secondVarRefp = VN_AS(*otherIt, VarRef);
                if (firstVarRefp->varp() == secondVarRefp->varp()) {
                    commonp = firstVarRefp;
                    continue;
                }
            }
            break;
        }
        return commonp;
    }
    void addBasicRandomizeBody(AstFunc* const basicRandomizep, AstClass* const nodep,
                               AstVar* randModeVarp, bool localOnly = false,
                               bool initModes = true) {
        UINFO(9, "addBasicRTB " << nodep);
        FileLine* const fl = nodep->fileline();
        AstVar* const basicFvarp = basicRandomizep->fvarp();
        AstVarRef* const basicFvarRefp = new AstVarRef{fl, basicFvarp, VAccess::WRITE};
        AstConst* const beginBasicValp = new AstConst{fl, AstConst::WidthedValue{}, 32, 1};
        basicRandomizep->addStmtsp(new AstAssign{fl, basicFvarRefp, beginBasicValp});
        if (!localOnly && m_modeVars.receiverSlot(nodep)) {
            V3Randomize::addReceiverWalk(m_modeVars, m_memberMap, basicRandomizep, nodep,
                                         basicFvarp);
            return;
        }
        AstNodeFTask* const newp = VN_AS(m_memberMap.findMember(nodep, "new"), NodeFTask);
        UASSERT_OBJ(newp, nodep, "No new() in class");
        nodep->foreachMember([&](AstClass* classp, AstVar* memberVarp) {
            if (!memberVarp->rand().isRandomizable() || m_modeVars.isReceiverList(memberVarp))
                return;
            const RandomizeMode randMode = {.asUQuad = memberVarp->user1()};
            if (initModes && randMode.usesMode
                && !memberVarp->rand().isRand()) {  // Not randomizable by default
                AstDynArraySel* const setp = new AstDynArraySel{
                    nodep->fileline(),
                    new AstVarRef{fl, VN_AS(randModeVarp->user2p(), NodeModule), randModeVarp,
                                  VAccess::WRITE},
                    new AstConst{nodep->fileline(), randMode.index}};
                setp->dtypeSetUInt32();
                newp->addStmtsp(new AstAssign{fl, setp, new AstConst{fl, 0}});
            }
            if (localOnly && handleClassp(memberVarp))
                return;  // The graph walk visits each object once.
            if (memberVarp->user3()) return;  // Handled in constraints
            const AstNodeDType* const dtypep = memberVarp->dtypep()->skipRefp();
            if (const AstClassRefDType* const classRefp = VN_CAST(dtypep, ClassRefDType)) {
                if (classRefp->classp() == nodep) {
                    memberVarp->v3warn(E_UNSUPPORTED,
                                       "Unsupported: random member variable with the "
                                       "type of the containing class");
                    return;
                }
                AstFunc* const memberFuncp
                    = memberVarp->globalConstrained()
                          ? V3Randomize::newRandomizeFunc(m_memberMap, classRefp->classp(),
                                                          BASIC_RANDOMIZE_FUNC_NAME)
                          : V3Randomize::findClassSolve(m_memberMap, classRefp->classp());
                // A cycle of rand class handles makes the randomize functions recursive
                if (m_activeClasses.count(classRefp->classp())) memberFuncp->recursive(true);
                AstMethodCall* const callp
                    = new AstMethodCall{fl, new AstVarRef{fl, classp, memberVarp, VAccess::WRITE},
                                        memberFuncp->name()};
                callp->taskp(memberFuncp);
                callp->dtypeFrom(memberFuncp);
                AstVarRef* const basicFvarRefReadp = basicFvarRefp->cloneTree(false);
                basicFvarRefReadp->access(VAccess::READ);
                AstNodeStmt* updatep = new AstAssign{fl, basicFvarRefp->cloneTree(false),
                                                     new AstAnd{fl, basicFvarRefReadp, callp}};
                if (!memberVarp->globalConstrained()) {
                    updatep = visitRandHandleOnce(basicRandomizep, callp->fromp(),
                                                  classRefp->classp(), updatep);
                }
                AstIf* const assignIfNotNullp = new AstIf{
                    fl,
                    new AstNeq{fl, new AstVarRef{fl, classp, memberVarp, VAccess::READ},
                               new AstConst{fl, AstConst::Null{}}},
                    updatep};
                basicRandomizep->addStmtsp(wrapIfRandMode(nodep, memberVarp, assignIfNotNullp));
            } else {
                AstVar* const randcVarp = newRandcVarsp(memberVarp, nodep);
                AstVarRef* const refp
                    = new AstVarRef{memberVarp->fileline(), classp, memberVarp, VAccess::WRITE};
                AstNodeStmt* const stmtp = newRandStmtsp(fl, refp, randcVarp, basicFvarp);
                if (!refp->backp()) VL_DO_DANGLING(refp->deleteTree(), refp);
                basicRandomizep->addStmtsp(
                    new AstBegin{fl, m_uniqueNames.get("__VrandBlock"), stmtp, false});
            }
        });
    }

    // Creates a lvalue reference to the randomize mode var. Called by visit(AstNodeFTaskRef*)
    AstNodeExpr* makeModeAssignLhs(FileLine* const fl, AstNodeExpr* const fromp,
                                   AstVar* const modeVarp) {
        // For static constraint mode vars, always use VarRef (not MemberRef).
        // At this point V3Class hasn't run yet, so user2p may be nullptr.
        // Generate VarRef with classp as module; V3Scope will update varScopep later
        // when the variable is moved to the class package.
        if (modeVarp->lifetime().isStatic()) {
            // Hint owning class so V3Scope resolves from derived call sites.
            if (fromp) VL_DO_DANGLING(fromp->unlinkFrBack()->deleteTree(), fromp);
            return new AstVarRef{fl, VN_AS(modeVarp->user2p(), NodeModule), modeVarp,
                                 VAccess::WRITE};
        } else if (!fromp) {
            // Called on the current instance
            return new AstVarRef{fl, VN_AS(modeVarp->user2p(), NodeModule), modeVarp,
                                 VAccess::WRITE};
        } else {
            AstMemberRef* const memberRefp = new AstMemberRef{fl, fromp->unlinkFrBack(), modeVarp};
            memberRefp->access(VAccess::WRITE);
            return memberRefp;
        }
    }
    // A bulk setter is called on the target object once, even when it has no constraints.
    AstTask* getSetConstraintModesTask(AstClass* classp) {
        const std::string name = "__VsetConstraintModes";
        if (AstTask* const foundp = VN_CAST(m_memberMap.findMember(classp, name), Task)) {
            return foundp;
        }
        FileLine* const fl = classp->fileline();
        AstTask* const taskp = new AstTask{fl, name};
        taskp->classMethod(true);
        classp->addMembersp(taskp);
        m_memberMap.insert(classp, taskp);
        AstVar* const valuep = new AstVar{fl, VVarType::MEMBER, "__Vmode", VFlagBitPacked{}, 1};
        valuep->lifetime(VLifetime::AUTOMATIC_EXPLICIT);
        valuep->funcLocal(true);
        valuep->direction(VDirection::INPUT);
        taskp->addDeclsp(valuep);
        for (AstVar* const modesp :
             {getConstraintModeVar(classp), getStaticConstraintModeVar(classp)}) {
            if (!modesp) continue;
            AstVarRef* const lhsp
                = new AstVarRef{fl, VN_AS(modesp->user2p(), NodeModule), modesp, VAccess::WRITE};
            taskp->addStmtsp(
                makeModeSetLoop(fl, lhsp, new AstVarRef{fl, valuep, VAccess::READ}, true));
        }
        return taskp;
    }
    // Replace the node with an assignment to the mode variable. Called by visit(AstNodeFTaskRef*)
    void replaceWithModeAssign(AstNodeFTaskRef* const ftaskRefp, AstNode* const receiverp,
                               AstNodeExpr* const lhsp) {
        replaceWithModeAssignAndAppend(ftaskRefp, receiverp, lhsp, nullptr);
    }
    // Append BEFORE swap; backp()/nextp() unreliable after replaceWith.
    void replaceWithModeAssignAndAppend(AstNodeFTaskRef* const ftaskRefp, AstNode* const receiverp,
                                        AstNodeExpr* const lhsp, AstNode* const appendStmtp) {
        FileLine* const fl = ftaskRefp->fileline();
        if (ftaskRefp->argsp()) {
            UASSERT_OBJ(VN_IS(ftaskRefp->backp(), StmtExpr), ftaskRefp, "Should be a statement");
            AstNodeExpr* const rhsp = ftaskRefp->argsp()->exprp()->unlinkFrBack();
            AstNode* newStmtp = nullptr;
            if (receiverp) {
                // Called on a rand member variable/constraint. Set the variable/constraint's
                // mode
                const RandomizeMode rmode = {.asUQuad = receiverp->user1()};
                UASSERT_OBJ(rmode.usesMode, ftaskRefp, "Failed to set usesMode");
                AstDynArraySel* const setp
                    = new AstDynArraySel{fl, lhsp, new AstConst{fl, rmode.index}};
                setp->dtypeSetUInt32();
                newStmtp = new AstAssign{fl, setp, rhsp};
            } else {
                // For rand_mode: Called on 'this' or a non-rand class instance.
                // For constraint_mode: Called on a class instance.
                // Set the rand mode of all members
                newStmtp = makeModeSetLoop(fl, lhsp, rhsp, m_ftaskp);
            }
            if (appendStmtp) newStmtp->addNext(appendStmtp);
            m_stmtp->replaceWith(newStmtp);
            VL_DO_CLEAR(pushDeletep(m_stmtp), m_stmtp = nullptr);
        } else {
            UASSERT_OBJ(receiverp, ftaskRefp, "Should have receiver");
            UASSERT_OBJ(!appendStmtp, ftaskRefp, "Append path requires arg-form rand_mode");
            const RandomizeMode rmode = {.asUQuad = receiverp->user1()};
            UASSERT_OBJ(rmode.usesMode, ftaskRefp, "Failed to set usesMode");
            AstDynArraySel* const setp
                = new AstDynArraySel{fl, lhsp, new AstConst{fl, rmode.index}};
            setp->dtypeSetUInt32();
            ftaskRefp->replaceWith(setp);
            VL_DO_DANGLING(pushDeletep(ftaskRefp), ftaskRefp);
        }
    };

    // Wrap obj.randomize() with null guard: (obj != null) ? obj.randomize() : 0
    // IEEE 1800 requires randomize() on null handle to return 0.
    // Uses user4() to prevent re-wrapping during iterateChildren.
    void wrapRandomizeCallWithNullGuard(AstNodeFTaskRef* nodep) {
        AstMethodCall* const callp = VN_CAST(nodep, MethodCall);
        if (!callp) return;
        if (callp->user4SetOnce()) return;
        FileLine* const fl = callp->fileline();
        AstNodeExpr* const checkp
            = new AstNeq{fl, callp->fromp()->cloneTree(false), new AstConst{fl, AstConst::Null{}}};
        VNRelinker relinker;
        callp->unlinkFrBack(&relinker);
        relinker.relink(new AstCond{fl, checkp, callp, new AstConst{fl, 0}});
    }

    // Handle inline random variable control. After this, the randomize() call has no args
    void handleRandomizeArgs(AstNodeFTaskRef* const nodep) {
        if (!nodep->argsp()) return;
        // Strip the null literal arg. V3Width already rejected mixed/non-null
        // AstConst args.
        bool hasNullArg = false;
        for (AstArg* const argp : nodep->argspList()) {
            if (const AstConst* const constp = VN_CAST(argp->exprp(), Const)) {
                UASSERT_OBJ(constp->num().isNull(), constp,
                            "Non-null AstConst arg to randomize() should have been "
                            "rejected by V3Width");
                hasNullArg = true;
                VL_DO_DANGLING(argp->unlinkFrBack()->deleteTree(), argp);
            }
        }
        // This assumes arguments to always be a member sel from nodep->fromp(), if applicable
        // e.g. LinkDot transformed a.randomize(b, a.c) -> a.randomize(a.b, a.c)
        // Merge pins with common prefixes so that setting their rand mode doesn't interfere
        // with each other.
        // e.g. a.randomize(a.b, a.c, a.b.d) -> a.randomize(a.b, a.c)
        for (AstArg *argp = nodep->argsp(), *nextp = nullptr; argp; argp = nextp) {
            nextp = VN_AS(argp->nextp(), Arg);
            for (AstArg* const otherArgp : VNList<AstArg>{nextp}) {
                if (AstNodeExpr* const prefixp
                    = sliceToCommonPrefix(argp->exprp(), otherArgp->exprp())) {
                    if (prefixp == argp->exprp()) {
                        if (nextp == otherArgp) nextp = VN_AS(nextp->nextp(), Arg);
                        VL_DO_DANGLING(otherArgp->unlinkFrBack()->deleteTree(), otherArgp);
                        continue;
                    }
                }
                if (AstNodeExpr* const prefixp
                    = sliceToCommonPrefix(otherArgp->exprp(), argp->exprp())) {
                    if (prefixp == otherArgp->exprp()) {
                        VL_DO_DANGLING(argp->unlinkFrBack()->deleteTree(), argp);
                        break;
                    }
                }
            }
        }
        // Construct temp vars, and store and restore statements
        std::set<AstVar*> savedRandModeVarps;
        AstVar* tmpVarps = nullptr;
        AstNode* storeStmtsp = nullptr;
        AstNode* setStmtsp = nullptr;
        AstNodeStmt* restoreStmtsp = nullptr;
        for (AstArg* const argp : nodep->argspList()) {
            AstNodeExpr* exprp = argp->exprp();
            AstNodeExpr* const commonPrefixp = sliceToCommonPrefix(exprp, nodep);
            UASSERT_OBJ(commonPrefixp != exprp, nodep,
                        "Common prefix should be different than pin");
            FileLine* const fl = argp->fileline();
            while (exprp) {
                if (commonPrefixp == exprp) break;
                AstVar* const randVarp = getVarFromRef(exprp);
                AstClass* const classp = VN_AS(randVarp->user2p(), Class);
                AstVar* const randModeVarp = randVarp->lifetime().isStatic()
                                                 ? getStaticRandModeVar(classp)
                                                 : RandModeVars::randModeVarp(classp);
                UASSERT_OBJ(randModeVarp, randVarp,
                            "Rand var with rand_mode must have a mode array");
                if (savedRandModeVarps.find(randModeVarp) == savedRandModeVarps.end()) {
                    AstVar* const randModeTmpVarp
                        = makeTmpRandModeVar(exprp, randModeVarp, storeStmtsp, restoreStmtsp);
                    savedRandModeVarps.insert(randModeVarp);
                    tmpVarps = AstNode::addNext(tmpVarps, randModeTmpVarp);
                }
                const RandomizeMode randMode = {.asUQuad = randVarp->user1()};
                AstDynArraySel* const setp
                    = new AstDynArraySel{fl, makeModeVarRef(exprp, randModeVarp, VAccess::WRITE),
                                         new AstConst{fl, randMode.index}};
                setp->dtypeSetUInt32();
                setStmtsp
                    = AstNode::addNext(setStmtsp, new AstAssign{fl, setp, new AstConst{fl, 1}});
                exprp = getFromp(exprp);
            }
            VL_DO_DANGLING(argp->unlinkFrBack()->deleteTree(), argp);
        }
        if (hasNullArg) {  // Re-point to the per-class __Vrandomize_null wrapper
            AstClass* targetClassp = nullptr;
            AstMethodCall* const methodCallp = VN_CAST(nodep, MethodCall);
            if (methodCallp) {
                const AstNodeDType* const fromDTypep = methodCallp->fromp()->dtypep();
                const AstClassRefDType* const crdtp
                    = VN_CAST(fromDTypep->skipRefp(), ClassRefDType);
                UASSERT_OBJ(crdtp, nodep, "randomize(null) receiver is not a class type");
                targetClassp = crdtp->classp();
            } else {
                targetClassp = VN_CAST(m_modp, Class);
            }
            UASSERT_OBJ(targetClassp, nodep, "randomize(null) target class unresolved");
            AstFunc* const checkOnlyFuncp = getCreateRandomizeNullFunc(targetClassp);
            nodep->name(checkOnlyFuncp->name());
            nodep->taskp(checkOnlyFuncp);
            nodep->dtypeFrom(checkOnlyFuncp->dtypep());
        }
        if (tmpVarps) {
            UASSERT_OBJ(storeStmtsp && setStmtsp && restoreStmtsp, nodep, "Should have stmts");
            VNRelinker relinker;
            m_stmtp->unlinkFrBack(&relinker);
            AstNode* const stmtsp = storeStmtsp;
            stmtsp->addNext(setStmtsp);
            stmtsp->addNext(m_stmtp);
            stmtsp->addNext(restoreStmtsp);
            relinker.relink(stmtsp);
            // After relinking, so the function body is complete
            addTempVarsp(tmpVarps);
        }
    }

    // Create a class method `__Vrandomize_null` that implements the IEEE
    // 1800-2023 18.11 semantic: validate all declared constraints against the
    // current runtime values without assigning new ones. Body is:
    //   1. pre_randomize() -- always (IEEE 1800-2023 18.6.2; 18.11 has no
    //      carve-out for the null case).
    //   2. Compute result:
    //      - no constraints: `fvar = 1` (trivially satisfied; IEEE 18.11.1).
    //      - has constraints: clear solver constraints, re-run
    //        `__Vsetup_constraints`, then `fvar = gen.next_check_only(rng)`.
    //   3. if (fvar) post_randomize() -- IEEE 1800-2023 18.6.3 says
    //      post_randomize is not called when randomize() fails.
    AstFunc* getCreateRandomizeNullFunc(AstClass* const classp) {
        static constexpr const char* const name = "__Vrandomize_null";
        if (AstFunc* const existingp = VN_AS(m_memberMap.findMember(classp, name), Func)) {
            return existingp;
        }
        FileLine* const fl = classp->fileline();
        AstFunc* const funcp = V3Randomize::newRandomizeFunc(m_memberMap, classp, name);
        AstVar* const fvarp = funcp->fvarp();

        // 1. pre_randomize -- always
        addPrePostCall(classp, funcp, "pre_randomize");

        // 2. Compute result
        AstNodeExpr* const resultp = m_solverp->lowerCheckOnly(classp, funcp);
        funcp->addStmtsp(new AstAssign{fl, new AstVarRef{fl, fvarp, VAccess::WRITE}, resultp});

        // 3. post_randomize -- only if result is non-zero
        addPostRandomizeStmts(funcp, newPrePostCall(classp, "post_randomize"));

        return funcp;
    }

    // VISITORS
    void visit(AstNodeModule* nodep) override {
        VL_RESTORER(m_modp);
        VL_RESTORER(m_randCaseNum);
        m_modp = nodep;
        m_randCaseNum = 0;
        iterateChildren(nodep);
    }
    void visit(AstNodeFTask* nodep) override {
        VL_RESTORER(m_ftaskp);
        m_ftaskp = nodep;
        iterateChildren(nodep);
    }
    void visit(AstClass* nodep) override {
        // The constraints of the base classes are lowered with this class
        if (nodep->user1() && nodep->extendsp()) iterate(nodep->extendsp()->classp());
        VL_RESTORER(m_modp);
        VL_RESTORER(m_randCaseNum);
        m_modp = nodep;
        m_randCaseNum = 0;

        iterateChildren(nodep);
        if (!nodep->user1()) return;  // Doesn't need randomize, or already processed
        // Clear now so a cycle of rand class handles does not revisit this class
        nodep->user1(false);
        m_activeClasses.insert(nodep);
        UINFO(9, "Define randomize() for " << nodep);
        nodep->baseMostClassp()->needRNG(true);

        // Detect global-constraint ownership BEFORE the constraint items are
        // unlinked into setup tasks below (after that the member-selects are gone).
        // Constraints of a base class may be lowered already; use the recorded result.
        const AstClass* const basep = nodep->extendsp() ? nodep->extendsp()->classp() : nullptr;
        const bool basicFirst
            = classOwnsGlobalConstraint(nodep) || m_globalConstraintOwners.count(basep);
        if (basicFirst) {
            for (const AstClass* cp = nodep; cp;
                 cp = cp->extendsp() ? cp->extendsp()->classp() : nullptr) {
                m_globalConstraintOwners.insert(cp);
            }
        }

        FileLine* const fl = nodep->fileline();
        AstFunc* const entryp = V3Randomize::newRandomizeFunc(m_memberMap, nodep);
        AstFunc* const randomizep = V3Randomize::findClassSolve(m_memberMap, nodep);
        AstVar* const fvarp = randomizep->fvarp();
        AstVar* const randModeVarp = RandModeVars::randModeVarp(nodep);
        AstNodeStmt* prep = newPrePostCall(nodep, "pre_randomize");
        if (m_nestedCallbackClasses.count(nodep)) {
            AstTask* const preTaskp = getCreateNestedCallbackTask(nodep, "pre");
            populateNestedCallbackTask(preTaskp, nodep, "pre_randomize");
            prep = AstNode::addNextNull(prep, newNestedCallbackCall(entryp, preTaskp));
        }
        if (prep) entryp->addStmtsp(prep);
        if (entryp != randomizep) {
            entryp->addStmtsp(new AstAssign{fl, new AstVarRef{fl, entryp->fvarp(), VAccess::WRITE},
                                            new AstFuncRef{fl, randomizep}});
        }
        AstNode* const beforeSolvep
            = randomizep->stmtsp() ? randomizep->stmtsp()->lastp() : nullptr;

        // Both IS_RANDOMIZED and IS_RANDOMIZED_GLOBAL classes need full constraint support
        // IS_RANDOMIZED_GLOBAL classes can be randomized independently
        // Visiting an inline randomize() in a method may recursively lower another class.
        // Begin this class's solver registrations after all such visits.
        m_solverp->startClass(nodep);
        AstNodeExpr* const beginValp
            = m_solverp->lowerClassRandomize(nodep, randomizep, randModeVarp);

        AstFunc* const basicRandomizep
            = V3Randomize::newRandomizeFunc(m_memberMap, nodep, BASIC_RANDOMIZE_FUNC_NAME);
        if (m_modeVars.isWalkedClass(nodep)) {
            AstFunc* const localp
                = V3Randomize::newRandomizeFunc(m_memberMap, nodep, "__VBasicRandLocal");
            addBasicRandomizeBody(localp, nodep, randModeVarp, true,
                                  m_modeVars.receiverSlot(nodep));
        }
        addBasicRandomizeBody(basicRandomizep, nodep, randModeVarp);
        // A virtual override or either half of the solve may require rollback.
        const bool canFail
            = nodep->isExtended() || !beginValp->isOne() || !basicAlwaysSucceeds(basicRandomizep);
        AstVar* const arraysp = canFail && m_arraySnapshotClasses.count(nodep)
                                    ? newArraySnapshot(randomizep, false)
                                    : nullptr;
        if (canFail) {
            AstNodeStmt* const savep = newSnapshotCall(randomizep, nodep, false, arraysp);
            if (beforeSolvep) {
                beforeSolvep->addNextHere(savep);
            } else if (randomizep->stmtsp()) {
                randomizep->stmtsp()->addHereThisAsNext(savep);
            } else {
                randomizep->addStmtsp(savep);
            }
        }
        // A basicFirst owner basic-randomizes first, then the solver overrides the
        // constrained leaves, so a globally-constrained leaf (not user3) is still
        // basic-randomized when its type is randomized standalone.
        AstVarRef* const fvarRefp = new AstVarRef{fl, fvarp, VAccess::WRITE};
        randomizep->addStmtsp(new AstAssign{
            fl, fvarRefp, basicFirst ? new AstFuncRef{fl, basicRandomizep} : beginValp});

        // Back-end statements after the solver result; emit them after whichever
        // assignment below holds the solver call.
        if (!basicFirst) m_solverp->addAfterClassSolve(nodep, randomizep);

        AstVarRef* const fvarRefReadp = fvarRefp->cloneTree(false);
        fvarRefReadp->access(VAccess::READ);

        AstNodeExpr* const secondHalfp
            = basicFirst ? beginValp : new AstFuncRef{fl, basicRandomizep};
        // A failed solve must not randomize the unconstrained fields on its way out.
        randomizep->addStmtsp(new AstIf{
            fl, fvarRefReadp, new AstAssign{fl, fvarRefp->cloneTree(false), secondHalfp}});

        if (basicFirst) m_solverp->addAfterClassSolve(nodep, randomizep);

        finishArrays(randomizep, arraysp);

        // Call nested post_randomize on rand class-type members (IEEE 1800-2023 18.6.2)
        AstNodeStmt* postp = nullptr;
        if (m_nestedCallbackClasses.count(nodep)) {
            AstTask* const postTaskp = getCreateNestedCallbackTask(nodep, "post");
            populateNestedCallbackTask(postTaskp, nodep, "post_randomize");
            postp = newNestedCallbackCall(entryp, postTaskp);
        }
        postp = AstNode::addNextNull(postp, newPrePostCall(nodep, "post_randomize"));
        addPostRandomizeStmts(entryp, postp);
        if (canFail) addFailedRandomizeStmts(randomizep, nodep, arraysp);
        m_activeClasses.erase(nodep);
    }
    void visit(AstRandCase* nodep) override {
        // Evaluate weights in source order. Draw once from the total and choose
        // the first cumulative weight that reaches the draw.
        UINFOTREE(9, nodep, "", "rcin:");
        AstNodeDType* const sumDTypep = nodep->findUInt64DType();

        FileLine* const fl = nodep->fileline();
        const std::string name = "__Vrandcase" + cvtToStr(m_randCaseNum++);
        const auto newTemp = [&](const std::string& varName) {
            AstVar* const varp = new AstVar{fl, VVarType::BLOCKTEMP, varName, sumDTypep};
            varp->noSubst(true);
            varp->lifetime(VLifetime::AUTOMATIC_EXPLICIT);
            addTempVarsp(varp);
            return varp;
        };
        AstVar* const randVarp = newTemp(name);
        AstNodeStmt* weightsp = nullptr;
        unsigned itemIndex = 0;
        AstNodeExpr* sump = new AstConst{fl, AstConst::WidthedValue{}, 64, 0};
        AstIf* const firstIfsp
            = new AstIf{fl, new AstConst{fl, AstConst::BitFalse{}}, nullptr, nullptr};
        AstIf* ifsp = firstIfsp;

        for (AstCaseItem* const itemp : nodep->itemspList()) {
            AstNodeExpr* const condp = itemp->condsp()->unlinkFrBack();
            FileLine* const itemFl = itemp->fileline();
            const bool constant = VN_IS(sump, Const) && VN_IS(condp, Const);
            sump = new AstAdd{itemFl, sump, new AstExtend{itemFl, condp, 64}};
            if (constant) {
                sump = V3Const::constifyEdit(sump);
            } else {
                AstVar* const prefixp = newTemp(name + "__sum" + cvtToStr(itemIndex));
                AstVarRef* const destp = new AstVarRef{itemFl, prefixp, VAccess::WRITE};
                weightsp = AstNode::addNextNull(weightsp, new AstAssign{itemFl, destp, sump});
                sump = new AstVarRef{itemFl, prefixp, VAccess::READ};
            }
            ++itemIndex;
            AstNodeStmt* const stmtsp
                = itemp->stmtsp() ? itemp->stmtsp()->unlinkFrBackWithNext() : nullptr;
            AstVarRef* const randVarRefp = new AstVarRef{fl, randVarp, VAccess::READ};
            AstIf* const newifp = new AstIf{
                itemp->fileline(), new AstLte{itemFl, randVarRefp, sump->cloneTreePure(false)},
                stmtsp, nullptr};
            ifsp->addElsesp(newifp);
            ifsp = newifp;
        }
        AstDisplay* const dispp = new AstDisplay{
            fl, VDisplayType::DT_ERROR, "All randcase items had 0 weights (IEEE 1800-2023 18.16)",
            nullptr, nullptr};
        UASSERT_OBJ(m_modp, nodep, "randcase not under module");
        dispp->fmtp()->timeunit(m_modp->timeunit());
        ifsp->addElsesp(dispp);

        AstNodeExpr* const randp = new AstRand{fl, nullptr, false};
        randp->dtypeSetUInt64();
        AstVarRef* const randVarRefp = new AstVarRef{fl, randVarp, VAccess::WRITE};
        AstNode* const newp
            = new AstAssign{fl, randVarRefp,
                            new AstAdd{fl, new AstConst{fl, AstConst::Unsized64{}, 1},
                                       new AstModDiv{fl, randp, sump}}};
        newp->addNext(firstIfsp);
        if (debug() >= 9) newp->dumpTreeAndNext(cout, "-  rcnew: ");
        nodep->replaceWith(AstNode::addNextNull<AstNode>(weightsp, newp));
        VL_DO_DANGLING(pushDeletep(nodep), nodep);
    }
    void visit(AstNodeFTaskRef* nodep) override {
        if (nodep->name() == "rand_mode") {
            AstMethodCall* const methodCallp = VN_CAST(nodep, MethodCall);
            AstNodeExpr* const fromp = methodCallp ? methodCallp->fromp() : nullptr;
            const RandModeTarget randModeTarget = RandModeTarget::get(fromp, m_modp);
            UASSERT_OBJ(randModeTarget.classp, nodep,
                        "Should have checked in RandomizeMarkVisitor");
            AstVar* const receiverp = randModeTarget.receiverp;
            const bool isClassLevel = !(receiverp && receiverp->rand().isRand());
            // Class-level rand_mode(N) must also flush the shared static array.
            AstNode* classLevelStaticLoopp = nullptr;
            if (isClassLevel && nodep->argsp()) {
                if (AstVar* const sVarp = getStaticRandModeVar(randModeTarget.classp)) {
                    FileLine* const fl = nodep->fileline();
                    AstNodeExpr* const staticLhsp = makeModeAssignLhs(fl, nullptr, sVarp);
                    AstNodeExpr* const argClonep = nodep->argsp()->exprp()->cloneTreePure(false);
                    classLevelStaticLoopp = makeModeSetLoop(fl, staticLhsp, argClonep, m_ftaskp);
                }
            }
            const bool receiverIsStaticRand
                = receiverp && receiverp->rand().isRand() && receiverp->lifetime().isStatic();
            AstVar* const randModeVarp = receiverIsStaticRand
                                             ? getStaticRandModeVar(randModeTarget.classp)
                                             : RandModeVars::randModeVarp(randModeTarget.classp);
            if (!randModeVarp) {
                UASSERT_OBJ(isClassLevel && classLevelStaticLoopp, nodep,
                            "Per-instance rand_mode var missing without static fallback");
                UASSERT_OBJ(VN_IS(nodep->backp(), StmtExpr), nodep, "Should be a statement");
                m_stmtp->replaceWith(classLevelStaticLoopp);
                VL_DO_CLEAR(pushDeletep(m_stmtp), m_stmtp = nullptr);
                return;
            }
            AstNodeExpr* const lhsp
                = makeModeAssignLhs(nodep->fileline(), randModeTarget.fromp, randModeVarp);
            replaceWithModeAssignAndAppend(
                nodep, receiverp && receiverp->rand().isRand() ? receiverp : nullptr, lhsp,
                classLevelStaticLoopp);
            return;
        }

        if (nodep->name() == "constraint_mode") {
            AstMethodCall* const methodCallp = VN_CAST(nodep, MethodCall);
            AstNodeExpr* fromp = methodCallp ? methodCallp->fromp() : nullptr;
            AstConstraint* constrp = nullptr;
            AstClass* classp = VN_CAST(m_modp, Class);
            if (AstConstraintRef* const constrRefp = VN_CAST(fromp, ConstraintRef)) {
                constrp = constrRefp->constrp();
                fromp = constrRefp->fromp();
                if (fromp) classp = VN_AS(fromp->dtypep()->skipRefp(), ClassRefDType)->classp();
            } else if (fromp) {
                classp = VN_AS(fromp->dtypep()->skipRefp(), ClassRefDType)->classp();
            }
            UASSERT_OBJ(classp, nodep, "Failed to find class");
            FileLine* const fl = nodep->fileline();
            if (!constrp) {
                AstTask* const taskp = getSetConstraintModesTask(classp);
                AstArg* const argp = nodep->argsp()->unlinkFrBackWithNext();
                AstNodeFTaskRef* callp;
                if (fromp) {
                    callp = new AstMethodCall{fl, fromp->unlinkFrBack(), taskp->name(), argp};
                } else {
                    callp = new AstTaskRef{fl, taskp, argp};
                }
                callp->taskp(taskp);
                callp->classOrPackagep(classp);
                callp->dtypeSetVoid();
                nodep->replaceWith(callp);
                VL_DO_DANGLING(pushDeletep(nodep), nodep);
                return;
            }
            AstVar* const modeVarp = constrp->isStatic() ? getStaticConstraintModeVar(classp)
                                                         : getConstraintModeVar(classp);
            AstNodeExpr* const lhsp = makeModeAssignLhs(fl, fromp, modeVarp);
            replaceWithModeAssign(nodep, constrp, lhsp);
            return;
        }

        if (nodep->name() != "randomize") {
            // Iterate children so nested rand_mode/constraint_mode/randomize calls
            // inside function arguments are still visited and transformed
            iterateChildren(nodep);
            return;
        }

        if (nodep->classOrPackagep()
            && nodep->classOrPackagep() == v3Global.rootp()->stdPackagep()) {
            // Handle std::randomize; create wrapper function that calls basicStdRandomization on
            // each varref argument, then transform nodep to call that wrapper
            const bool inStaticContext = m_ftaskp && m_ftaskp->isStatic();
            AstVar* const stdrandp = createStdRandomGenerator(m_modp);
            AstFunc* const randomizeFuncp
                = V3Randomize::newRandomizeStdFunc(m_modp, m_inlineUniqueStdName.get(nodep));
            // When called from a static function, mark helper and stdrand as static
            // so V3Class moves them to __Vclpkg alongside the calling function
            if (inStaticContext) {
                stdrandp->lifetime(VLifetime::STATIC_EXPLICIT);
                randomizeFuncp->isStatic(true);
            }
            randomizeFuncp->addStmtsp(new AstAssign{
                nodep->fileline(),
                new AstVarRef{nodep->fileline(), randomizeFuncp->fvarp(), VAccess::WRITE},
                new AstConst{nodep->fileline(), AstConst::WidthedValue{}, 32, 1}});
            std::unique_ptr<CaptureVisitor> withCapturep;
            int argn = 0;
            AstWith* const withp = nodep->withp();
            // IEEE 1800-2023 18.6.3: "If randomize() fails, the constraints are infeasible, and
            // the random variables retain their previous values." Save every argument before
            // any basic randomization, and restore them if the solver fails.
            AstNodeStmt* restoreStmtsp = nullptr;
            AstNodeStmt* basicStmtsp = nullptr;
            for (const AstArg* const argp : nodep->argspList()) {
                AstNodeExpr* const exprp = argp->exprp();
                AstVar* const refvarp
                    = new AstVar{exprp->fileline(), VVarType::MEMBER,
                                 "__Varg"s + std::to_string(++argn), exprp->dtypep()};
                refvarp->setStdRandomizeArg();
                // Replace argument occurrences in 'with' clause with __Varg* reference.
                if (withp) {
                    withp->foreach([&](AstNodeExpr* exp) {
                        if (isSimilarNode(exp, exprp)) {
                            AstVarRef* const replaceVarp
                                = new AstVarRef{exprp->fileline(), refvarp, VAccess::READ};
                            exp->replaceWith(replaceVarp);
                            replaceVarp->user1(exp->user1());
                            replaceVarp->varp()->user2p(m_modp);
                            VL_DO_DANGLING(pushDeletep(exp), exp);
                        }
                    });
                }
                refvarp->direction(VDirection::REF);
                refvarp->funcLocal(true);
                refvarp->lifetime(VLifetime::AUTOMATIC_EXPLICIT);
                randomizeFuncp->addDeclsp(refvarp);
                if (withp) {
                    FileLine* const fl = exprp->fileline();
                    AstVar* const prevVarp
                        = new AstVar{fl, VVarType::BLOCKTEMP, "__Vprev"s + std::to_string(argn),
                                     exprp->dtypep()};
                    prevVarp->funcLocal(true);
                    prevVarp->lifetime(VLifetime::AUTOMATIC_EXPLICIT);
                    randomizeFuncp->addDeclsp(prevVarp);
                    randomizeFuncp->addStmtsp(
                        new AstAssign{fl, new AstVarRef{fl, prevVarp, VAccess::WRITE},
                                      new AstVarRef{fl, refvarp, VAccess::READ}});
                    restoreStmtsp = AstNode::addNextNull(
                        restoreStmtsp,
                        new AstAssign{fl, new AstVarRef{fl, refvarp, VAccess::WRITE},
                                      new AstVarRef{fl, prevVarp, VAccess::READ}});
                }

                auto* const refp = new AstVarRef{exprp->fileline(), refvarp, VAccess::READWRITE};
                basicStmtsp = AstNode::addNextNull(
                    basicStmtsp, newBasicStdStmtsp(refp, stdrandp, randomizeFuncp->fvarp()));
                if (!refp->backp()) pushDeletep(refp);
            }
            if (!withp && basicStmtsp) randomizeFuncp->addStmtsp(basicStmtsp);
            if (withp) {
                FileLine* const fl = nodep->fileline();
                withCapturep = std::make_unique<CaptureVisitor>(withp->exprp(), m_modp, nullptr);
                withCapturep->addFunctionArguments(randomizeFuncp);
                AstNodeExpr* const solverCallp = m_solverp->lowerStdRandomizeWith(
                    nodep, randomizeFuncp, withp->exprp()->unlinkFrBackWithNext(), stdrandp,
                    basicStmtsp);
                AstVar* const fvarp = randomizeFuncp->fvarp();
                AstNodeExpr* const andExprp
                    = new AstAnd{fl, new AstVarRef{fl, fvarp, VAccess::READ}, solverCallp};
                randomizeFuncp->addStmtsp(
                    new AstAssign{fl, new AstVarRef{fl, fvarp, VAccess::WRITE}, andExprp});
                if (restoreStmtsp) {
                    randomizeFuncp->addStmtsp(
                        new AstIf{fl, new AstLogNot{fl, new AstVarRef{fl, fvarp, VAccess::READ}},
                                  restoreStmtsp});
                }
                // Remove With nodes as processed
                VL_DO_DANGLING(withp->unlinkFrBack()->deleteTree(), withp);
            }
            // Replace the node with a call to that function
            nodep->name(randomizeFuncp->name());
            nodep->taskp(randomizeFuncp);
            nodep->dtypeFrom(randomizeFuncp->dtypep());
            if (VN_IS(m_modp, Class)) nodep->classOrPackagep(m_modp);
            if (withCapturep) nodep->addArgsp(withCapturep->getArgs());
            UINFOTREE(9, nodep, "", "std::rnd-call");
            UINFOTREE(9, randomizeFuncp, "", "std::rnd-func");
            return;
        }
        // Child calls in the generated basic method already have their receiver and null guard.
        if (m_ftaskp && m_ftaskp->name() == BASIC_RANDOMIZE_FUNC_NAME) return;
        handleRandomizeArgs(nodep);

        AstWith* const withp = nodep->withp();
        if (!withp) {
            iterateChildren(nodep);
            wrapRandomizeCallWithNullGuard(nodep);
            return;
        }
        withp->unlinkFrBack();
        iterateChildren(nodep);

        AstClass* classp = nullptr;
        if (AstMethodCall* const callp = VN_CAST(nodep, MethodCall)) {
            const AstNodeDType* const fromDTypep = callp->fromp()->dtypep();
            UASSERT_OBJ(fromDTypep, callp->fromp(), "Object dtype is not linked");
            const AstClassRefDType* const classrefdtypep
                = VN_CAST(fromDTypep->skipRefp(), ClassRefDType);
            UASSERT_OBJ(classrefdtypep, callp->fromp(),
                        "Randomize called on expression of non-class type "
                            << fromDTypep->skipRefp()->prettyDTypeNameQ()
                            << " (it should be detected earlier)");
            classp = classrefdtypep->classp();
            UASSERT_OBJ(classp, classrefdtypep, "Class type is unlinked to its ref type");
        } else {
            classp = VN_CAST(m_modp, Class);
            UASSERT_OBJ(classp, m_modp, "Module not class, should have failed in V3Width");
        }
        // A derived receiver can introduce constrained children (and their array sizes).
        // Use the ordinary class-specific lowering so its inline solve runs the same
        // size, resize and value phases as a direct call on that concrete receiver.
        const std::vector<AstClass*>& receivers = inlineReceiverOverrides(classp);
        const string methodName = m_inlineUniqueNames.get(nodep);
        for (AstClass* const subp : receivers) {
            AstWith* const copy = withp->cloneTree(false);
            makeInlineRandomize(nodep, classp, subp, methodName, copy, true);
            VL_DO_DANGLING(copy->deleteTree(), copy);
        }
        AstFunc* const randomizeFuncp
            = makeInlineRandomize(nodep, classp, classp, methodName, withp, !receivers.empty());

        // Replace the node with a call to that function
        nodep->name(randomizeFuncp->name());
        nodep->taskp(randomizeFuncp);
        nodep->dtypeFrom(randomizeFuncp->dtypep());
        nodep->classOrPackagep(classp);
        UINFO(9, "Added `%s` randomization procedure");
        wrapRandomizeCallWithNullGuard(nodep);
        VL_DO_DANGLING(withp->deleteTree(), withp);
    }
    const std::vector<AstClass*>& inlineReceiverOverrides(AstClass* const classp) {
        const auto entry = m_inlineReceivers.emplace(classp, std::vector<AstClass*>{});
        auto& receivers = entry.first->second;
        if (entry.second) {
            const auto children = m_subclasses.find(classp);
            if (children != m_subclasses.end()) {
                for (AstClass* const subp : children->second) {
                    if (subp->existsMember([](const AstClass*, const AstVar* varp) {
                            return varp->rand().isRandomizable() && handleClassp(varp);
                        })) {
                        receivers.push_back(subp);
                    }
                }
            }
        }
        return receivers;
    }
    AstFunc* makeInlineRandomize(AstNodeFTaskRef* nodep, AstClass* lexicalClassp,
                                 AstClass* receiverp, const string& methodName,
                                 AstWith* constraintp, bool hasOverrides) {
        if (receiverp->user1()) {
            // We need to first ensure that the class constraints are transformed
            // NOTE: This is safe only because AstClass visit function overwrites all
            // nesting-dependent state variables
            iterate(receiverp);
        }

        AstFunc* const randomizeFuncp
            = V3Randomize::newRandomizeFunc(m_memberMap, receiverp, methodName, hasOverrides);

        // A base-handle `randomize() with` must still reach a derived
        // pre/post_randomize. Route them through per-class virtual wrappers
        // when the static handle type participates in inheritance.
        const std::pair<bool, bool> prePostWrap = receiverp->isExtended()
                                                      ? buildPrePostVirtualWrappers(receiverp)
                                                      : std::pair<bool, bool>{false, false};
        if (prePostWrap.first) {
            addVirtualPrePostCall(randomizeFuncp, receiverp, "pre_randomize");
        } else {
            addPrePostCall(receiverp, randomizeFuncp, "pre_randomize");
        }

        // Call nested pre_randomize on rand class-type members (IEEE 1800-2023 18.6.2)
        if (m_nestedCallbackClasses.count(receiverp)) {
            AstTask* const preTaskp = getCreateNestedCallbackTask(receiverp, "pre");
            if (!preTaskp->stmtsp()) {
                populateNestedCallbackTask(preTaskp, receiverp, "pre_randomize");
            }
            randomizeFuncp->addStmtsp(newNestedCallbackCall(randomizeFuncp, preTaskp));
        }
        AstVar* const arraysp = m_arraySnapshotClasses.count(receiverp)
                                    ? newArraySnapshot(randomizeFuncp, false)
                                    : nullptr;
        randomizeFuncp->addStmtsp(newSnapshotCall(randomizeFuncp, receiverp, false, arraysp));

        // Detach the expression and prepare variable copies
        // (randomize() in class method is a FuncRef, not a MethodCall)
        const AstMethodCall* const callp = VN_CAST(nodep, MethodCall);
        const bool selfTarget = !callp || VN_IS(callp->fromp(), ThisRef);
        const CaptureVisitor captured{constraintp->exprp(), m_modp,   lexicalClassp, !callp,
                                      selfTarget,           receiverp};
        // Add function arguments
        captured.addFunctionArguments(randomizeFuncp);

        AstFunc* const basicRandomizeFuncp
            = V3Randomize::newRandomizeFunc(m_memberMap, receiverp, BASIC_RANDOMIZE_FUNC_NAME);
        AstFuncRef* const basicRandomizeFuncCallp
            = new AstFuncRef{nodep->fileline(), basicRandomizeFuncp};

        // Constraint setup and solver calls, which also set the return value
        m_solverp->lowerInlineRandomize(nodep, receiverp, randomizeFuncp,
                                        constraintp->exprp()->unlinkFrBackWithNext(),
                                        captured.getThisp(), basicRandomizeFuncCallp);

        // Call nested post_randomize on rand class-type members (IEEE 1800-2023 18.6.2)
        AstNodeStmt* postp = nullptr;
        if (m_nestedCallbackClasses.count(receiverp)) {
            AstTask* const postTaskp = getCreateNestedCallbackTask(receiverp, "post");
            if (!postTaskp->stmtsp()) {
                populateNestedCallbackTask(postTaskp, receiverp, "post_randomize");
            }
            postp = newNestedCallbackCall(randomizeFuncp, postTaskp);
        }
        postp = AstNode::addNextNull(
            postp, prePostWrap.second ? newVirtualPrePostCall(receiverp, "post_randomize")
                                      : newPrePostCall(receiverp, "post_randomize"));
        finishArrays(randomizeFuncp, arraysp);
        addPostRandomizeStmts(randomizeFuncp, postp);
        addFailedRandomizeStmts(randomizeFuncp, receiverp, arraysp);

        if (receiverp == lexicalClassp) {
            nodep->addArgsp(captured.getArgs());
        } else if (AstArg* const argsp = captured.getArgs()) {
            VL_DO_DANGLING(argsp->deleteTree(), argsp);
        }
        return randomizeFuncp;
    }
    void visit(AstConstraint* nodep) override {
        VL_RESTORER(m_constraintp);
        m_constraintp = nodep;
        iterateChildren(nodep);
    }
    void visit(AstCMethodHard* nodep) override {
        iterateChildren(nodep);
        if (m_constraintp) m_solverp->lowerConstraintMethod(m_modp, m_constraintp, nodep);
    }
    void visit(AstNodeStmt* nodep) override {
        VL_RESTORER(m_stmtp);
        m_stmtp = nodep;
        iterateChildren(nodep);
    }
    void visit(AstNode* nodep) override { iterateChildren(nodep); }

public:
    // CONSTRUCTORS
    RandomizeVisitor(AstNetlist* nodep, RandModeVars& modeVars)
        : m_inlineUniqueNames{"__Vrandwith"}
        , m_modeVars{modeVars}
        , m_solverp{v3Global.solverBackendp()->newLowering(m_memberMap, m_uniqueNames, m_modeVars,
                                                           deleter())} {
        findSnapshotClasses(nodep);
        createRandomizeClassVars(nodep);
        // Flag local constraint leaves as solver-owned so __VBasicRand skips them.
        // Runs before any class is lowered. Only a randomized class counts, and
        // only a leaf owned by the constraint's own class: a leaf reached through
        // a global constraint stays basic-randomized so a standalone randomize()
        // of its type still randomizes it (issue #7833); a class-typed sub-object
        // is skipped so its own members are still basic-randomized.
        nodep->foreach([&](AstClass* const classp) {
            if (!classp->user1()) return;
            classp->foreachMember([&](AstClass* const ownerClassp, AstConstraint* const constrp) {
                constrp->foreach([&](AstMemberRef* const memberRefp) {
                    AstVar* const varp = memberRefp->varp();
                    if (VN_IS(varp->dtypep()->skipRefp(), ClassRefDType)) return;
                    if (VN_AS(varp->user2p(), NodeModule) != ownerClassp) return;
                    if (!varp->user3()) varp->user3(true);
                });
            });
        });

        iterate(nodep);
        connectBasicVisits(nodep);
        nodep->foreach([&](AstConstraint* constrp) {
            VL_DO_DANGLING(pushDeletep(constrp->unlinkFrBack()), constrp);
        });
    }
    ~RandomizeVisitor() override {
        V3Stats::addStat("Randomize, class descendant entries", m_statDescendants);
    }
};

//######################################################################
// Randomize method class functions

// A nested array method can use its own iterator or a differently named outer iterator.
const AstWith* V3Randomize::lambdaScopep(const AstLambdaArgRef* refp) {
    for (const AstNode* p = refp->aboveLoopp(); p; p = p->aboveLoopp()) {
        const AstWith* const withp = VN_CAST(p, With);
        if (!withp) continue;
        const AstLambdaArgRef* const declp
            = refp->index() ? withp->indexArgRefp() : withp->valueArgRefp();
        if (declp->name() == refp->name()) return withp;
    }
    return nullptr;
}

// At width resolution the original scope-randomize arguments are still present.
// During solver lowering those arguments have been replaced by marked temporaries.
bool V3Randomize::isRandomIndex(const AstNodeExpr* indexp, const AstNodeFTaskRef* scopeCallp) {
    return indexp->exists([&](const AstNode* exprp) {
        if (const AstLambdaArgRef* const refp = VN_CAST(exprp, LambdaArgRef)) {
            if (refp->index()) return false;
            const AstWith* const withp = lambdaScopep(refp);
            if (!withp) return false;
            const AstNode* const ownerp = withp->backp();
            if (const AstCMethodHard* const methodp = VN_CAST(ownerp, CMethodHard)) {
                return isRandomIndex(methodp->fromp(), scopeCallp);
            }
            if (const AstMethodCall* const methodp = VN_CAST(ownerp, MethodCall)) {
                return isRandomIndex(methodp->fromp(), scopeCallp);
            }
            return false;
        }
        const AstVar* varp;
        if (const AstNodeVarRef* const refp = VN_CAST(exprp, NodeVarRef)) {
            varp = refp->varp();
        } else if (const AstMemberRef* const refp = VN_CAST(exprp, MemberRef)) {
            varp = refp->varp();
        } else {
            return false;
        }
        return scopeCallp ? argContainsVar(scopeCallp, varp)
                          : varp->rand().isRandomizable() || varp->isStdRandomizeArg();
    });
}

bool V3Randomize::argContainsVar(const AstNodeFTaskRef* callp, const AstVar* varp) {
    for (AstArg* const argp : callp->argspList()) {
        const AstNodeExpr* exprp = argp->exprp();
        // Traverse through expression to find the base variable
        while (exprp) {
            if (const AstNodeVarRef* const varrefp = VN_CAST(exprp, NodeVarRef)) {
                if (varrefp->varp() == varp) return true;
                break;
            }
            if (const AstMemberRef* const memberRefp = VN_CAST(exprp, MemberRef)) {
                if (memberRefp->varp() == varp) return true;
                exprp = memberRefp->fromp();
            } else if (const AstArraySel* const arrselp = VN_CAST(exprp, ArraySel)) {
                exprp = arrselp->fromp();
            } else if (const AstDynArraySel* const selp = VN_CAST(exprp, DynArraySel)) {
                exprp = selp->fromp();
            } else if (const AstStructSel* const strselp = VN_CAST(exprp, StructSel)) {
                exprp = strselp->fromp();
            } else if (const AstCMethodHard* const methodp = VN_CAST(exprp, CMethodHard)) {
                exprp = methodp->fromp();
            } else {
                break;
            }
        }
    }
    return false;
}

void V3Randomize::randomizeNetlist(AstNetlist* nodep) {
    UINFO(2, __FUNCTION__ << ":");
    {
        RandModeVars modeVars{nodep};
        const RandomizeMarkVisitor markVisitor{nodep, modeVars};
        const RandomizeVisitor randomizeVisitor{nodep, modeVars};
    }
    V3Global::dumpCheckGlobalTree("randomize", 0, dumpTreeEitherLevel() >= 3);
}

AstFunc* V3Randomize::findClassSolve(VMemberMap& memberMap, AstNodeModule* classp) {
    if (AstFunc* const bodyp = VN_CAST(memberMap.findMember(classp, NESTED_SOLVE_FUNC_NAME), Func))
        return bodyp;
    return VN_CAST(memberMap.findMember(classp, "randomize"), Func);
}

AstFunc* V3Randomize::newRandomizeFunc(VMemberMap& memberMap, AstClass* nodep,
                                       const std::string& name, bool allowVirtual,
                                       bool childDType) {
    AstFunc* funcp = VN_AS(memberMap.findMember(nodep, name), Func);
    if (!funcp) {
        v3Global.useRandomizeMethods(true);
        if (childDType) {
            funcp = new AstFunc{nodep->fileline(), name, VFlagChildDType{},
                                new AstBasicDType{nodep->fileline(), VBasicDTypeKwd::INT}};
        } else {
            // IEEE says int return of 0/1
            funcp = new AstFunc{nodep->fileline(), name,
                                nodep->findBitDType(32, 32, VSigning::SIGNED)};
        }
        funcp->fileline()->warnOff(V3ErrorCode::NORETURN, true);
        funcp->classMethod(true);
        funcp->isVirtual(allowVirtual && nodep->isExtended());
        nodep->addMembersp(funcp);
        memberMap.insert(nodep, funcp);
    }
    return funcp;
}

AstFunc* V3Randomize::newRandomizeStdFunc(AstNodeModule* nodep, const std::string& name) {
    AstFunc* funcp = nullptr;
    v3Global.useRandomizeMethods(true);
    funcp = new AstFunc{nodep->fileline(), name, nodep->findBitDType(32, 32, VSigning::SIGNED)};
    if (VN_IS(nodep, Class)) {
        funcp->classMethod(true);
    } else {
        funcp->classMethod(true);
        funcp->isStatic(true);
    }
    nodep->addStmtsp(funcp);
    return funcp;
}

AstFunc* V3Randomize::newSRandomFunc(VMemberMap& memberMap, AstClass* nodep) {
    AstClass* const basep = nodep->baseMostClassp();
    AstFunc* funcp = VN_AS(memberMap.findMember(basep, "srandom"), Func);
    if (!funcp) {
        v3Global.useRandomizeMethods(true);
        AstNodeDType* const dtypep
            = basep->findBitDType(32, 32, VSigning::SIGNED);  // IEEE says argument 0/1
        AstVar* const ivarp = new AstVar{basep->fileline(), VVarType::MEMBER, "seed", dtypep};
        ivarp->lifetime(VLifetime::AUTOMATIC_EXPLICIT);
        ivarp->funcLocal(true);
        ivarp->direction(VDirection::INPUT);
        funcp = new AstFunc{basep->fileline(), "srandom"};
        funcp->addDeclsp(ivarp);
        funcp->classMethod(true);
        funcp->isVirtual(false);
        basep->addMembersp(funcp);
        memberMap.insert(basep, funcp);
        // For std::process, seed the per-process RNG via m_process->srandom()
        // For regular classes, seed the per-object RNG via __Vm_rng
        AstCStmt* const cstmtp = new AstCStmt{basep->fileline()};
        if (basep->name() == "process") {
            cstmtp->add("m_process->srandom(");
        } else {
            cstmtp->add("__Vm_rng.srandom(");
            basep->needRNG(true);
        }
        cstmtp->add(new AstVarRef{basep->fileline(), ivarp, VAccess::READ});
        cstmtp->add(");");
        funcp->addStmtsp(cstmtp);
    }
    return funcp;
}
