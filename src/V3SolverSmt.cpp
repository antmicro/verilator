// -*- mode: C++; c-file-style: "cc-mode" -*-
//*************************************************************************
// DESCRIPTION: Verilator: SMT-LIB constraint solver back-end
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
// V3SolverSmt's Transformations:
//
// Implements V3SolverBackend for solvers driven through SMT-LIB2 text by the
// VlRandomizer runtime (include/verilated_random.h), e.g. z3 or cvc5.
//
// Each class with constraints:
//      * gets a VlRandomizer member ('constraint'), set up in new()
//      * each constraint block becomes a <name>_setup_constraint task, which
//        registers variables (write_var) and adds SMT-LIB expressions (hard,
//        soft) built by ConstraintExprVisitor; __Vsetup_constraints calls them
//        in priority order (deepest-nested global constraints first)
//      * randomize() clears, re-runs the setup and calls the solver; arrays
//        with constrained sizes take a two-phase solve (sizes, then elements)
// Each randomize() with {...} and std::randomize() with {...}:
//      * lowers its constraints into a local VlRandomizer, derived from the
//        class one for randomize() with {...}
//
// Runs within the V3Randomize pass, and uses the AstNode user fields it
// documents; those owned by this back-end are:
//  AstVar::user3()         -> bool. Handled in constraints (shared with front end)
//  AstClass::user3p()      -> AstVar*.  Constrained randomizer variable
//  AstConstraint::user2p() -> AstTask*. Pointer to constraint setup procedure
//  AstConstraint::user3p() -> AstTask*. Pointer to resize procedure
//  AstLogIf::user4() -> bool. Condition outside a hoisted soft expression
//  AstConstraintIf::user4() -> bool. Guard of a globally solved array element
//  AstVarRef::user4() -> bool. Source size expression, excluding synthetic size bounds
//  AstCMethodHard::user4() -> bool. Row size treated as state under an optional constraint
//  AstVar::user4p()        -> AstVar*.  Size variable for constrained queues
//
//*************************************************************************

#include "V3PchAstNoMT.h"  // VL_MT_DISABLED_CODE_UNIT

#include "verilatedos.h"

#include "V3SolverSmt.h"

#include "V3Const.h"
#include "V3File.h"
#include "V3MemberMap.h"
#include "V3Randomize.h"
#include "V3Task.h"
#include "V3UniqueNames.h"

#include <unordered_map>

VL_DEFINE_DEBUG_FUNCTIONS;

//######################################################################
// Helpers shared by the lowering visitors

class SmtUtil final {
public:
    // The solver names a copied constraint through its declared path. Its emitted native
    // field accesses and method calls use the class selected by constraint dispatch.
    static void narrowConstraintReceivers(VMemberMap& memberMap, AstNode* bodyp) {
        bodyp->foreach([&](AstNodeExpr* exprp) {
            if (AstMemberRef* const memberp = VN_CAST(exprp, MemberRef)) {
                AstClass* const declp = VN_CAST(memberp->varp()->user2p(), Class);
                if (AstNodeExpr* const castp
                    = V3Randomize::narrowReceiver(memberMap, memberp->fromp(), declp)) {
                    memberp->fromp(castp);
                }
            } else if (AstMethodCall* const callp = VN_CAST(exprp, MethodCall)) {
                if (!callp->taskp() || callp->taskp()->isStatic()) return;
                AstClass* const declp = VN_CAST(callp->taskp()->aboveLoopp(), Class);
                if (AstNodeExpr* const castp
                    = V3Randomize::narrowReceiver(memberMap, callp->fromp(), declp)) {
                    callp->fromp(castp);
                }
            }
        });
    }

    // Walk up the extends chain from classp to find the nearest ancestor (starting
    // with classp itself) that has its own persistent VlRandomizer generator
    // variable (stored in AstClass::user3p()). That is normally classp itself, or
    // otherwise the base-most class, since createRandomGenerator() only creates
    // one on a class that owns class-level constraints; a purely-derived class
    // with no constraints of its own has no user3p() and defers to its base.
    static AstVar* getRandomGenerator(AstClass* const classp) {
        if (classp->user3p()) return VN_AS(classp->user3p(), Var);
        if (classp->extendsp()) return getRandomGenerator(classp->extendsp()->classp());
        return nullptr;
    }

    // Create __Vsetup_constraints function if non existant inside memberMap,
    // if existant return one already present
    static AstTask* getCreateConstraintSetupFunc(AstClass* classp, VMemberMap& memberMap) {
        static const char* const name = "__Vsetup_constraints";
        AstTask* setupAllTaskp = VN_AS(memberMap.findMember(classp, name), Task);
        if (setupAllTaskp) return setupAllTaskp;
        setupAllTaskp = new AstTask{classp->fileline(), "__Vsetup_constraints"};
        setupAllTaskp->classMethod(true);
        setupAllTaskp->isVirtual(true);
        classp->addMembersp(setupAllTaskp);
        memberMap.insert(classp, setupAllTaskp);
        return setupAllTaskp;
    }

    // Solver variable name for a constrained dynamic or queue size.
    static std::string sizeVarName(const RandomizeVarNames& varNames, const AstVar* const varp) {
        return "__V" + varNames.name(varp) + "_size";
    }

    // A nested size belongs to a path of rand handles in the object being solved.
    static std::string sizeVarName(const RandomizeVarNames& varNames,
                                   const AstMemberRef* memberp) {
        std::string path;
        const AstNodeExpr* fromp = memberp;
        while (const AstMemberRef* const partp = VN_CAST(fromp, MemberRef)) {
            if (!partp->varp()->rand().isRandomizable()) return "";
            path = GLOBAL_CONSTRAINT_SEPARATOR + varNames.name(partp) + path;
            fromp = partp->fromp();
        }
        const AstVarRef* const rootp = VN_CAST(fromp, VarRef);
        if (!rootp || !rootp->varp()->rand().isRandomizable()) return "";
        return "__V" + varNames.name(rootp) + path + "_size";
    }

    // A field reached through a non-rand handle or array belongs to solver state.
    static bool hasStateContainer(const AstNodeExpr* exprp) {
        while (exprp) {
            if (const AstMemberRef* const memberp = VN_CAST(exprp, MemberRef)) {
                if (!memberp->varp()->rand().isRandomizable()) return true;
                exprp = memberp->fromp();
            } else if (const AstNodeSel* const selp = VN_CAST(exprp, NodeSel)) {
                if (selp->bitp()->user1()) return false;
                exprp = selp->fromp();
            } else {
                const AstVarRef* const refp = VN_CAST(exprp, VarRef);
                return refp && !refp->varp()->rand().isRandomizable();
            }
        }
        return false;
    }

    // Element of a dynamic array or queue, counted from the front
    static bool isFrontElementSel(const AstNode* nodep) {
        if (const AstQueueSel* const selp = VN_CAST(nodep, QueueSel)) return !selp->fromBack();
        return VN_IS(nodep, DynArraySel);
    }

    // A queue field selected through a known index of an array of random class handles.
    static AstNodeExpr* indexedFieldRootp(AstNodeExpr* fieldp) {
        const AstMemberRef* const memberp = VN_CAST(fieldp, MemberRef);
        if (!memberp || !memberp->varp()->rand().isRandomizable()) return nullptr;
        AstNodeExpr* arrayp = memberp->fromp();
        if (!VN_IS(arrayp->dtypep()->skipRefp(), ClassRefDType)) return nullptr;
        while (VN_IS(arrayp, ArraySel) || VN_IS(arrayp, AssocSel) || isFrontElementSel(arrayp)) {
            const AstNodeSel* const selp = VN_AS(arrayp, NodeSel);
            if (selp->bitp()->user1()) return nullptr;
            arrayp = selp->fromp();
        }
        if (arrayp == memberp->fromp()) return nullptr;
        if (hasStateContainer(arrayp)) return nullptr;
        if (const AstMemberRef* const refp = VN_CAST(arrayp, MemberRef)) {
            return refp->varp()->rand().isRandomizable() ? arrayp : nullptr;
        }
        const AstVarRef* const refp = VN_CAST(arrayp, VarRef);
        return refp && refp->varp()->rand().isRandomizable() ? arrayp : nullptr;
    }

    // Find the storage and the subscripts for a subarray size.
    static AstNodeExpr* rowBasep(const RandomizeVarNames& varNames, AstCMethodHard* sizep,
                                 std::vector<AstNodeExpr*>* indicesp = nullptr,
                                 bool allowSolverIndex = false) {
        if (sizep->method() != VCMethod::DYN_SIZE || sizep->user4()) return nullptr;
        AstNodeExpr* basep = sizep->fromp();
        bool symbolic = false;
        bool allDynamic = true;
        while (VN_IS(basep, ArraySel) || isFrontElementSel(basep)) {
            AstNodeSel* const selp = VN_AS(basep, NodeSel);
            symbolic |= selp->bitp()->user1() != 0;
            if (symbolic && !allowSolverIndex) return nullptr;
            AstNodeDType* const dtp = selp->fromp()->dtypep()->skipRefp();
            allDynamic &= (VN_IS(dtp, QueueDType) || VN_IS(dtp, DynArrayDType))
                          && selp->bitp()->width() == 32;
            if (indicesp) indicesp->push_back(selp->bitp());
            basep = selp->fromp();
        }
        if (symbolic && (!allDynamic || !VN_IS(basep, VarRef))) return nullptr;
        if (basep == sizep->fromp()) return nullptr;
        if (const AstVarRef* const refp = VN_CAST(basep, VarRef)) {
            return refp->varp()->rand().isRandomizable() || refp->varp()->isStdRandomizeArg()
                       ? basep
                       : nullptr;
        }
        const AstMemberRef* const memberp = VN_CAST(basep, MemberRef);
        return memberp && (!sizeVarName(varNames, memberp).empty() || indexedFieldRootp(basep))
                   ? basep
                   : nullptr;
    }

    // An indexed object's outer dimension is materialized in the first row-size
    // phase. Its subarrays must wait for that dimension to exist.
    static size_t rowSolveDepth(AstNodeExpr* basep, size_t subscripts) {
        return subscripts + (indexedFieldRootp(basep) ? 1 : 0);
    }

    static AstNodeExpr* objectFieldArrayp(AstCMethodHard* sizep) {
        if (sizep->method() != VCMethod::DYN_SIZE || sizep->user4()) return nullptr;
        return indexedFieldRootp(sizep->fromp());
    }

    // These guards choose an existing receiver before the size solver runs.
    static bool nativeReceiverGuard(const AstConstraintIf* nodep) {
        const AstNeq* const neqp = VN_CAST(nodep->condp(), Neq);
        const AstConst* const nullp = neqp ? VN_CAST(neqp->rhsp(), Const) : nullptr;
        const bool handleGuard = nullp && nullp->num().isNull()
                                 && VN_IS(neqp->lhsp()->dtypep()->skipRefp(), ClassRefDType);
        const AstEq* const eqp = VN_CAST(nodep->condp(), Eq);
        const bool rootAlias = eqp && VN_IS(eqp->rhsp(), ThisRef);
        return handleGuard || rootAlias || nodep->user4();
    }

    // A solve-before item orders variables; it does not constrain container size.
    static bool isSolveBeforeItem(const AstNode* nodep) {
        while ((nodep = nodep->aboveLoopp())) {
            if (VN_IS(nodep, ConstraintBefore)) return true;
            if (VN_IS(nodep, ConstraintExpr)) return false;
        }
        return false;
    }

    // Look through unpacked array dimensions to the element type
    static AstNodeDType* arrayElementDTypep(AstNodeDType* dtypep) {
        dtypep = dtypep->skipRefp();
        while (dtypep->isNonPackedArray()) dtypep = dtypep->subDTypep()->skipRefp();
        return dtypep;
    }

    // Whether dtypep is, or contains anywhere through unpacked array/struct
    // nesting, a real value. A packed struct can't hold one (IEEE disallows
    // real as a packed-struct member), so it's never worth descending into.
    static bool dtypeContainsReal(AstNodeDType* dtypep) {
        dtypep = dtypep->skipRefp();
        if (AstNodeDType* const subp = dtypep->subDTypep()) return dtypeContainsReal(subp);
        if (const AstNodeUOrStructDType* const structp = VN_CAST(dtypep, NodeUOrStructDType)) {
            if (structp->packed()) return false;
            for (AstMemberDType* const memberp : structp->memberspList()) {
                if (dtypeContainsReal(memberp->subDTypep())) return true;
            }
            return false;
        }
        const AstBasicDType* const basicp = VN_CAST(dtypep, BasicDType);
        return basicp && basicp->isDouble();
    }
    // Constraint items are lowered in place, so while lowered they are held in the declarations
    // of a temporary block. When lowered to statements, the block stands where these go.
    static AstBegin* newItemsHolderp(FileLine* fl, AstNode* itemsp) {
        AstBegin* const holderp = new AstBegin{fl, "[EditWrapper]", nullptr, false};
        holderp->addDeclsp(itemsp);
        return holderp;
    }
    // Replace 'holderp' with the statements the items it holds were lowered to
    static void replaceWithLowered(AstBegin* holderp) {
        if (AstNode* const stmtsp = holderp->declsp()) {
            holderp->addNextHere(VN_AS(stmtsp->unlinkFrBackWithNext(), NodeStmt));
        }
        VL_DO_DANGLING(holderp->unlinkFrBack()->deleteTree(), holderp);
    }
};

//######################################################################
// Visitor that turns constraints into template strings for solvers

class ConstraintExprVisitor final : public VNVisitor {
    // NODE STATE
    // AstVar::user3() -> bool. Handled in constraints
    // AstNodeExpr::user1()    -> bool. Depending on a randomized variable
    // AstMemberRef::user2p()  -> AstNodeModule*. Pointer to containing module
    // VNuser3InUse m_inuser3; (Allocated for use in RandomizeVisitor)

    const RandomizeVarNames& m_varNames;  // Maps declarations to names used in solver expressions
    AstVar* const m_receiverListp;  // Array of objects registered for this randomization
    AstVar* const m_receiverSlotp;  // Index of the current object in the receiver array
    std::unordered_set<const AstVar*> m_receiverFields;

    const bool m_needOrder;  // Design has a function in a constraint expression
    const std::set<const AstFunc*>& m_hiddenFunctions;  // Base bodies with another implementation
    const std::set<AstVar*>& m_guardedSizeVars;  // Size proxies with a conditional owner
    AstClass* const m_classp;  // Class being processed
    AstBegin* const m_inlineInitBlockp;  // Block to add write_var calls to
                                         // (may be null, then new() is used)
    AstNodeFTask* const m_memberrefInitTaskp;  // Fallback for memberref write_var when
                                               // classp has no randomize() (inherited members)
    AstNodeFTask* const m_constrSetupTaskp;  // Setup task of the constraint (may be null)
    std::vector<AstNode*>* const m_nativeBlocksp;  // Out-of-line code for a copied constraint
    AstVar* const m_genp;  // VlRandomizer variable of the class
    AstVar* m_randModeVarp;  // Relevant randmode state variable
    bool m_wantSingle = false;  // Whether to merge constraint expressions with LOGAND
    VMemberMap& m_memberMap;  // Member names cached for fast lookup
    bool m_structSel = false;  // Marks when inside structSel
                               // (used to format "%s.%s" for struct arrays and nested structs)
    bool m_deferRandModeHoist = false;  // Wait for the complete struct member path
    std::set<std::string>& m_writtenVars;  // Track which variable paths have write_var generated
                                           // (shared across all constraints)
    std::set<std::string> m_inlineWrittenVars;  // Per-instance tracking for inline constraints
                                                // and registrations in m_constrSetupTaskp
    VInsertionSet<AstVar*>* m_sizeConstrainedArraysp = nullptr;  // Arrays with size constraints
    std::set<std::string> m_reducedSizes;  // Sizes that determine a reduction's element terms
    size_t m_rowDepth = 0;  // Deepest constrained subarray in the current expression
    // Branch predicates leading to the row reference currently being lowered.
    struct RowGuard final {
        const RowGuard* outerp;
        AstNodeExpr* exprp;
        bool invert;
    };
    const RowGuard* m_rowGuardp = nullptr;
    int m_boundRank = -1;  // Indices bound by the enclosing symbolic foreach, or -1 outside it
    bool m_elemSetText = false;  // Constraint text is built from the elements of a rand array
    AstNodeExpr* m_conditionp = nullptr;  // Condition under which current expression is defined
                                          // (nullptr == always defined)
    AstNodeFTask* m_prepareConstrainedArraysp = nullptr;  // Grow arrays for indexed struct access
    uint32_t* m_uniqueConstraintIdp = nullptr;  // Current ID of unique call
    V3UniqueNames& m_uniqueNames;  // Unique names of temporaries, and of blocks holding them
    std::set<std::string> m_rangeConstrainedEnums;  // Enums that are already range-constrained
    AstBegin* m_objectElementBodyp = nullptr;  // Active, non-null object element
    AstBegin* m_foreachBodyp = nullptr;  // Holder of the body of the innermost constraint-foreach
    std::set<const AstVar*> m_foreachIdxVars;  // Index vars of all enclosing constraint-foreaches
    // Solver variables named by constraints folded into a single expression (m_wantSingle)
    // by a top-level if; empty except between that fold and m_foldTakerp taking them over
    std::set<std::string> m_constraintVars;
    // Constraint replacing the top-level if whose folded names m_constraintVars holds
    const AstConstraintExpr* m_foldTakerp = nullptr;
    // Where the variable references being lowered record their solver names. Set by
    // visit(AstConstraintExpr*), the only visit reaching a variable reference: the other
    // constraint items either move their expressions into one or never iterate them.
    std::set<std::string>* m_constraintVarsp = nullptr;
    struct OrderReads final {
        std::set<std::pair<unsigned, std::string>> names;
        bool dynamic = false;
    };
    OrderReads m_foldOrder;  // Reads of the branches folded into m_foldTakerp
    OrderReads* m_orderp = nullptr;
    unsigned m_callDepth = 0;
    bool m_inFunctionBody = false;
    std::map<const AstVar*, AstVar*>
        m_argumentValues;  // Evaluated SMT operands for indexed actuals
    bool* m_keepArgumentp = nullptr;  // Actual argument records a runtime-selected name
    bool m_inSoft = false;  // Collect names in a soft expression
    AstNodeExpr** m_indexedMemberNamepp = nullptr;  // Full registration name of this indexed field
    bool m_inSoftGuard = false;  // Visiting a guard outside a soft expression

    // Compare complete index expressions, including selected bits and referenced declarations.
    // The corresponding solver name is still formatted with the evaluated index at run time.
    std::unordered_map<VNRef<AstNodeExpr>, string> m_indexNames;
    std::set<string> m_loopWrittenVars;  // Registrations in the current foreach or type guard

    string indexName(AstNodeExpr* const indexp) {
        const auto it = m_indexNames.find(*indexp);
        if (it != m_indexNames.end()) return it->second;
        AstNodeExpr* const keyp = indexp->cloneTree(false);
        pushDeletep(keyp);  // Keep the key stable as the original expression is lowered
        return m_indexNames.emplace(*keyp, m_uniqueNames.get("__Vindex")).first->second;
    }

    class NestedAccessPath final {
        AstMemberRef* m_topNestedArrayMemberRefp
            = nullptr;  // Top node of nested array/member access
        AstSFormatF* m_nestedNameFormatTopp = nullptr;  // Top node of variable's name format
        AstSFormatF* m_nestedNameFormatp = nullptr;  // Last node of variable's name format

        std::string m_smtName;  // string name for shouldWriteVar checking

    public:
        void addVarNamePart(AstSFormatF* const nodep, const std::string& name) {
            if (!m_nestedNameFormatp) {
                m_nestedNameFormatTopp = nodep;
                m_nestedNameFormatp = m_nestedNameFormatTopp;
            } else {
                m_nestedNameFormatp->prependExprsp(nodep);
            }
            m_nestedNameFormatp = nodep;

            m_smtName.insert(0, "." + name);
        }

        AstMemberRef* accessTree() { return m_topNestedArrayMemberRefp; }
        const std::string& smtName() { return m_smtName; }

        AstStmtExpr* makeWriteVarStmt(AstVar* varp, AstVar* genp) {
            AstCMethodHard* const methodp = new AstCMethodHard{
                varp->fileline(),
                new AstVarRef{varp->fileline(), VN_AS(genp->user2p(), NodeModule), genp,
                              VAccess::READWRITE},
                VCMethod::RANDOMIZER_WRITE_OBJECT_VAR};
            methodp->dtypeSetVoid();

            methodp->addPinsp(m_topNestedArrayMemberRefp);  // Variable

            AstNodeDType* const dtypep = m_topNestedArrayMemberRefp->dtypep();
            const size_t width = SmtUtil::arrayElementDTypep(dtypep)->width();
            methodp->addPinsp(new AstConst{dtypep->fileline(), AstConst::Unsized64{}, width});

            methodp->addPinsp(m_nestedNameFormatTopp);  // Solver name
            m_nestedNameFormatp = nullptr;

            methodp->addPinsp(
                new AstConst{dtypep->fileline(), AstConst::Unsized64{},
                             static_cast<uint64_t>(dtypep->dimensions(false).second)});

            m_topNestedArrayMemberRefp = nullptr;
            return methodp->makeStmt();
        }

        AstNodeExpr* cloneName() { return m_nestedNameFormatTopp->cloneTree(false); }

        void error() {
            VL_DO_DANGLING(m_topNestedArrayMemberRefp->deleteTree(), m_topNestedArrayMemberRefp);
        }

        explicit NestedAccessPath(AstMemberRef* topMemberRefp)
            : m_topNestedArrayMemberRefp{topMemberRefp} {}
        ~NestedAccessPath() {
            if (m_nestedNameFormatp) {
                VL_DO_CLEAR(m_nestedNameFormatTopp->deleteTree(),
                            m_nestedNameFormatTopp = nullptr);
                m_nestedNameFormatp = nullptr;
            }
        }
    };
    NestedAccessPath* m_nestedAccessp = nullptr;  // Indicates state of nested access

    static AstEnumDType* enumElementDTypep(AstNodeDType* dtypep) {
        dtypep = dtypep->skipRefToEnump();
        while (dtypep->isNonPackedArray()) dtypep = dtypep->subDTypep()->skipRefToEnump();
        return VN_CAST(dtypep, EnumDType);
    }

    // Register the legal values for the scalar or array of this enum type.
    static AstCMethodHard* createEnumConstraint(FileLine* const fl, AstNodeExpr* const namep,
                                                AstEnumDType* const enumDtp,
                                                AstVar* const genVarp) {
        AstNodeModule* const genModp = VN_AS(genVarp->user2p(), NodeModule);
        AstCMethodHard* const callp
            = new AstCMethodHard{fl, new AstVarRef{fl, genModp, genVarp, VAccess::READWRITE},
                                 VCMethod::RANDOMIZER_VAR_DOMAIN, namep};
        callp->addPinsp(
            new AstConst{fl, AstConst::String{}, v3Global.solverBackendp()->enumDomain(enumDtp)});
        callp->dtypeSetVoid();
        return callp;
    };

    // Routes nested sub-objects with static rand vars when the outer class has none.
    AstVar* findStaticRandModeVarMember(AstClass* classp) const {
        while (true) {
            if (AstVar* const varp
                = VN_CAST(m_memberMap.findMember(classp, "__Vstaticrandmode"), Var)) {
                return varp;
            }
            AstClassExtends* const extendsp = classp->extendsp();
            if (!extendsp) return nullptr;
            classp = extendsp->classp();
        }
    }
    // Reference to the static rand_mode array of a static variable's own class, if any
    AstVarRef* newStaticRandModeRefp(const AstVar* varp) const {
        AstClass* const classp = VN_CAST(varp->user2p(), Class);
        AstVar* const modeVarp = varp->lifetime().isStatic() && classp
                                     ? findStaticRandModeVarMember(classp)
                                     : nullptr;
        if (!modeVarp) return nullptr;
        return new AstVarRef{varp->fileline(), VN_AS(modeVarp->user2p(), NodeModule), modeVarp,
                             VAccess::READ};
    }

    // True when the aggregate is reached through rand-qualified struct members only
    bool isRandQualifiedPath(const AstNodeExpr* nodep) {
        while (nodep) {
            if (const AstStructSel* const selp = VN_CAST(nodep, StructSel)) {
                if (VN_IS(selp->memberp()->parentp(), StructDType)
                    && !selp->memberp()->rand().isRandomizable()) {
                    return false;
                }
                nodep = selp->fromp();
            } else if (const AstArraySel* const selp = VN_CAST(nodep, ArraySel)) {
                nodep = selp->fromp();
            } else if (const AstDynArraySel* const selp = VN_CAST(nodep, DynArraySel)) {
                nodep = selp->fromp();
            } else if (const AstQueueSel* const selp = VN_CAST(nodep, QueueSel)) {
                nodep = selp->fromp();
            } else if (const AstCMethodHard* const methodp = VN_CAST(nodep, CMethodHard)) {
                nodep = methodp->fromp();
            } else {
                break;
            }
        }
        return true;
    }

    // IEEE 1800-2023 18.4: all rand members of a rand unpacked struct are solved
    // concurrently, so unreferenced rand members must still reach the solver.
    static void markStructConstrainedRandRecurse(AstNodeDType* const dtypep) {
        AstStructDType* const structp = VN_CAST(SmtUtil::arrayElementDTypep(dtypep), StructDType);
        if (!structp || structp->packed()) return;
        structp->markConstrainedRand(true);
        for (AstMemberDType* const memberp : structp->memberspList()) {
            // Non-rand members keep their value. TODO: randc members are solved as
            // plain rand (uniform); per-member cyclic state is not generated for structs.
            if (!memberp->rand().isRandomizable()) continue;
            memberp->markConstrainedRand(true);
            markStructConstrainedRandRecurse(memberp->subDTypep());
        }
    }

    // Build full path for a MemberRef chain (e.g., "obj.l2.l3.l4")
    std::string buildMemberPath(const AstMemberRef* const memberRefp) {
        const AstNode* fromp = memberRefp->fromp();
        if (const AstVarRef* const refp = VN_CAST(fromp, VarRef)) {
            // Base case: reached root VarRef
            return m_varNames.name(refp) + "." + m_varNames.name(memberRefp);
        } else if (const AstMemberRef* const fromRefp = VN_CAST(fromp, MemberRef)) {
            // Recursive case: build path from outer levels
            return buildMemberPath(fromRefp) + "." + m_varNames.name(memberRefp);
        }
        memberRefp->v3fatalSrc("Unexpected node type in MemberRef chain");
        return "";
    }
    // C++ initializer list of the recorded symbols
    static std::string constraintVarsList(const std::set<std::string>& vars) {
        std::string list = "{";
        for (const std::string& name : vars) {
            if (list.size() > 1) list += ", ";
            list += "\"" + name + "\"";
        }
        return list + "}";
    }

    static std::string orderList(const OrderReads& order) {
        std::string list = "{";
        for (const auto& read : order.names) {
            if (list.size() != 1) list += ", ";
            list += "{" + cvtToStr(read.first) + ", \"" + read.second + "\"}";
        }
        return list + "}";
    }
    void runtimeOrder() {
        m_orderp->dynamic = true;
        if (m_keepArgumentp) *m_keepArgumentp = true;
    }
    void editOrderBranch(AstNodeExpr* exprp) {
        if (!m_orderp) {
            iterate(exprp);
            return;
        }
        OrderReads arm;
        VNRelinker relink;
        exprp->unlinkFrBack(&relink);
        {
            VL_RESTORER(m_orderp);
            m_orderp = &arm;
            exprp = VN_AS(iterateSubtreeReturnEdits(exprp), NodeExpr);
        }
        if (!arm.names.empty()) {
            FileLine* const fl = exprp->fileline();
            AstCExpr* const callp = new AstCExpr{fl};
            callp->dtypeSetString();
            callp->add(new AstVarRef{fl, VN_AS(m_genp->user2p(), NodeModule), m_genp,
                                     VAccess::READWRITE});
            callp->add(".orderBranch(");
            callp->add(exprp);
            callp->add(", " + orderList(arm) + ")");
            // Keep the already-lowered SMT text opaque if an enclosing constraint
            // visits the conditional again while constructing its result.
            exprp = new AstSFormatF{fl, "%s", false, callp};
        }
        if (!arm.names.empty() || arm.dynamic) runtimeOrder();
        relink.relink(exprp);
    }

    static AstNodeExpr* getFromp(const AstNodeExpr* const nodep) {
        if (const AstDynArraySel* const selp = VN_CAST(nodep, DynArraySel)) return selp->fromp();
        if (const AstQueueSel* const selp = VN_CAST(nodep, QueueSel)) return selp->fromp();
        return getSelFromp(nodep);
    }
    static bool isSelOrMethod(const AstNode* nodep) {
        return VN_IS(nodep, StructSel) || VN_IS(nodep, DynArraySel) || VN_IS(nodep, QueueSel)
               || VN_IS(nodep, CMethodHard);
    }

    std::string extractSolveBeforeBaseName(const AstNodeExpr* exprp) {
        while (const AstNodeExpr* const fromp = getFromp(exprp)) exprp = fromp;
        if (const AstVarRef* const vrefp = VN_CAST(exprp, VarRef)) return m_varNames.name(vrefp);
        return "";
    }

    // Solver name of the element at index 'idxp' of the array named 'namep'. The index is
    // formatted as 32 bits, so as 8 hex digits.
    static AstNodeExpr* newElementNamep(FileLine* fl, AstNodeExpr* namep, AstNodeExpr* idxp) {
        AstNodeExpr* const idx32p
            = adjustWidth(fl, idxp->cloneTreePure(false), 32, VSigning::UNSIGNED);
        AstSFormatF* const hexp = new AstSFormatF{fl, "%x", false, idx32p};
        AstNodeExpr* const prefixp
            = new AstConcatN{fl, namep, new AstConst{fl, AstConst::String{}, "."}};
        return new AstConcatN{fl, prefixp, hexp};
    }

    // Solver name of the variable referenced by the selects and array elements in 'nodep'
    AstNodeExpr* buildNamePrefix(FileLine* fl, const AstNodeExpr* const nodep) {
        if (const AstVarRef* const refp = VN_CAST(nodep, VarRef)) {
            return new AstConst{fl, AstConst::String{}, m_varNames.name(refp)};
        }

        // Empty if not rooted in a variable, as under an unsupported MemberRef reported below
        const AstArraySel* const fixedp = VN_CAST(nodep, ArraySel);
        const AstAssocSel* const assocp = VN_CAST(nodep, AssocSel);
        const AstNodeExpr* const fromp = fixedp   ? fixedp->fromp()
                                         : assocp ? assocp->fromp()
                                                  : getFromp(nodep);
        AstNodeExpr* const namep
            = fromp ? buildNamePrefix(fl, fromp) : new AstConst{fl, AstConst::String{}, ""};

        if (VN_IS(nodep, StructSel) || VN_IS(nodep, MemberRef)) {
            return new AstConcatN{
                fl, namep, new AstConst{fl, AstConst::String{}, "." + m_varNames.name(nodep)}};
        } else if (assocp) {
            AstNodeExpr* const keyp = assocp->bitp()->cloneTreePure(false);
            return new AstSFormatF{fl, "%s." + keyHexFormat(keyp->dtypep()->skipRefp()), false,
                                   AstNode::addNext(namep, keyp)};
        } else if (fixedp) {
            // Fixed handle arrays use the width of their normalized subscript in the solver name.
            return new AstSFormatF{
                fl, "%s.%x", false,
                AstNode::addNext<AstNodeExpr>(namep, fixedp->bitp()->cloneTreePure(false))};
        } else if (SmtUtil::isFrontElementSel(nodep)) {
            return newElementNamep(fl, namep, VN_AS(nodep, NodeSel)->bitp());
        } else if (VN_IS(nodep, QueueSel)) {
            nodep->v3fatalSrc("Unexpected queue select from back");
        } else if (VN_IS(nodep, CMethodHard)) {
            nodep->v3fatalSrc("Unexpected CMethodHard: " << nodep->prettyTypeNameQ());
        }
        return namep;
    }

    // Solver name of a solve-before variable reference, as a string expression.
    // Handles simple vars, struct selects, and array element selects (for foreach).
    AstNodeExpr* buildPathExpr(FileLine* const fl, const AstNodeExpr* nodep,
                               const std::string selName) {
        AstNodeExpr* const namep = buildNamePrefix(fl, nodep);
        if (selName.empty()) return namep;
        return new AstConcatN{fl, namep, new AstConst{fl, AstConst::String{}, "." + selName}};
    }

    // Helper: get fromp from MemberRef or StructSel
    static AstNodeExpr* getSelFromp(const AstNodeExpr* exprp) {
        if (const AstMemberRef* const memberRefp = VN_CAST(exprp, MemberRef))
            return memberRefp->fromp();
        if (const AstStructSel* const sp = VN_CAST(exprp, StructSel)) return sp->fromp();
        return nullptr;
    }

    // Solver name of a solve-before variable reference, as a string expression.
    // Returns nullptr for unsupported expression types.
    AstNodeExpr* buildSolveBeforeNameExpr(FileLine* fl, AstNodeExpr* exprp) {
        if (const AstVarRef* const varrefp = VN_CAST(exprp, VarRef)) {
            return new AstConst{fl, AstConst::String{}, m_varNames.name(varrefp)};
        }
        // Handle MemberRef or StructSel (V3Width converts MemberRef -> StructSel for structs)
        if (AstNodeExpr* const selFromp = getSelFromp(exprp)) {
            const std::string selName = m_varNames.name(exprp);
            // Check if fromp chain contains ArraySel (e.g., cfg[i].w)
            if (const AstArraySel* const arrSelp = VN_CAST(selFromp, ArraySel)) {
                return newElementNamep(fl, buildNamePrefix(fl, arrSelp->fromp()), arrSelp->bitp());
            }
            // Static member path (obj.field)
            if (const AstVarRef* const vp = VN_CAST(selFromp, VarRef)) {
                return new AstConst{fl, AstConst::String{}, m_varNames.name(vp) + "." + selName};
            }
            if (VN_IS(selFromp, MemberRef) || VN_IS(selFromp, StructSel)
                || VN_IS(selFromp, DynArraySel) || VN_IS(selFromp, QueueSel)) {
                return buildPathExpr(fl, selFromp, selName);
            }
            return nullptr;
        }
        if (const AstCMethodHard* const methodp = VN_CAST(exprp, CMethodHard)) {
            if (methodp->method() == VCMethod::DYN_SIZE
                || methodp->method() == VCMethod::ASSOC_SIZE) {
                const AstVar* varp = nullptr;
                if (const AstVarRef* const varrefp = VN_CAST(methodp->fromp(), VarRef)) {
                    varp = varrefp->varp();
                } else if (const AstMemberRef* const memberp
                           = VN_CAST(methodp->fromp(), MemberRef)) {
                    const std::string name = SmtUtil::sizeVarName(m_varNames, memberp);
                    if (name.empty()) return nullptr;
                    return new AstConst{fl, AstConst::String{}, name};
                }
                if (varp) {
                    // The size may be introduced later by an inline constraint; the solver
                    // ignores the edge when no size variable is registered.
                    return new AstConst{fl, AstConst::String{},
                                        SmtUtil::sizeVarName(m_varNames, varp)};
                }
            }
        }
        if (VN_IS(exprp, DynArraySel) || VN_IS(exprp, QueueSel)) {
            return buildPathExpr(fl, exprp, "");
        }
        if (const AstArraySel* const selp = VN_CAST(exprp, ArraySel)) {
            return newElementNamep(fl, buildNamePrefix(fl, selp->fromp()), selp->bitp());
        }
        if (VN_IS(exprp, AssocSel)) return buildNamePrefix(fl, exprp);
        // Packed struct member: SEL(ARRAYSEL(...)) -- bit select on array element.
        // Solver registers the whole element, so promote to array element level.
        if (const AstSel* const bitSelp = VN_CAST(exprp, Sel)) {
            return buildSolveBeforeNameExpr(fl, bitSelp->fromp());
        }
        return nullptr;
    }

    static AstSFormatF* getConstFormat(AstNodeExpr* nodep) {
        return new AstSFormatF{nodep->fileline(), (nodep->width() & 3) ? "#b%b" : "#x%x", false,
                               nodep};
    }
    bool editFormat(AstNodeExpr* nodep) {
        if (nodep->user1()) return false;
        // A state expression in a selected constraint still uses the concrete receiver.
        castDerivedMembers(nodep);
        // Replace computable expression with SMT constant
        VNRelinker handle;
        nodep->unlinkFrBack(&handle);
        handle.relink(getConstFormat(nodep));
        return true;
    }
    AstNodeExpr* wrapWithCond(AstNodeExpr* const exprp, AstNodeExpr* const condp,
                              const int width) {
        if (condp) {
            FileLine* const flp = exprp->fileline();
            return new AstCond{
                flp, condp, exprp,
                getConstFormat(new AstConst{flp, AstConst::WidthedValue{}, width, 0})};
        }
        return exprp;
    }
    bool hasRowSize(AstNode* nodep) const {
        return nodep && nodep->exists([this](AstNodeExpr* exprp) {
            if (const auto* const refp = VN_CAST(exprp, VarRef))
                return refp->user4() && m_guardedSizeVars.count(refp->varp());
            AstCMethodHard* const methodp = VN_CAST(exprp, CMethodHard);
            return methodp
                   && (SmtUtil::rowBasep(m_varNames, methodp, nullptr, true)
                       || SmtUtil::objectFieldArrayp(methodp));
        });
    }
    AstNodeExpr* rowGuardTerm(FileLine* fl) {
        VL_RESTORER(m_rowGuardp);
        const RowGuard* const guardp = m_rowGuardp;
        m_rowGuardp = nullptr;
        // These are extra uses of the same predicates; their dependencies already belong
        // to the source rule. In particular a guard outside a soft is not its operand.
        VL_RESTORER(m_inSoftGuard);
        m_inSoftGuard = true;
        VL_RESTORER(m_orderp);
        m_orderp = nullptr;
        VL_RESTORER(m_constraintVarsp);
        std::set<std::string> ignored;
        m_constraintVarsp = &ignored;
        VL_RESTORER(m_conditionp);
        m_conditionp = nullptr;
        AstNodeExpr* termp = nullptr;
        for (const RowGuard* p = guardp; p; p = p->outerp) {
            AstNodeExpr* const formattedp
                = VN_AS(iterateSubtreeReturnEdits(newGuardp(p->exprp, p->invert)), NodeExpr);
            AstNodeExpr* const nextp = wrapWithCond(formattedp, m_conditionp, 1);
            m_conditionp = nullptr;
            termp = termp ? new AstSFormatF{fl, "(bvand %s %s)", false,
                                            AstNode::addNext(termp, nextp)}
                          : nextp;
        }
        return termp;
    }
    AstSFormatF* editSMT(AstNodeExpr* nodep, AstNodeExpr* lhsp = nullptr,
                         AstNodeExpr* rhsp = nullptr, AstNodeExpr* thsp = nullptr) {
        // Replace incomputable (result-dependent) expression with SMT expression
        std::string smtExpr = nodep->emitSMT();  // Might need child width (AstExtend)
        if (smtExpr == "") {
            nodep->v3warn(E_UNSUPPORTED, "Unsupported expression inside constraint");
            return nullptr;
        }

        const int lhsWidth = lhsp ? lhsp->width() : 0;
        const int rhsWidth = rhsp ? rhsp->width() : 0;
        const int thsWidth = thsp ? thsp->width() : 0;
        AstNodeExpr* lhsCondp = nullptr;
        AstNodeExpr* rhsCondp = nullptr;
        AstNodeExpr* thsCondp = nullptr;

        // Logical implication and conditional expressions can contain a size only in one arm.
        const bool guardedRows = (VN_IS(nodep, LogIf) || VN_IS(nodep, Cond))
                                 && (hasRowSize(rhsp) || hasRowSize(thsp));
        AstNodeExpr* const rowCondp = guardedRows ? lhsp->cloneTreePure(false) : nullptr;
        if (lhsp) {
            // A guard outside a soft expression does not make that expression
            // reference the guard variables (IEEE 1800-2023 18.5.13.2).
            VL_RESTORER(m_inSoftGuard);
            if (VN_IS(nodep, LogIf) && nodep->user4()) m_inSoftGuard = true;
            VL_RESTORER(m_conditionp);
            m_conditionp = nullptr;
            lhsp = VN_AS(iterateSubtreeReturnEdits(lhsp->backp() ? lhsp->unlinkFrBack() : lhsp),
                         NodeExpr);
            lhsCondp = m_conditionp;
        }
        if (rhsp) {
            VL_RESTORER(m_rowGuardp);
            const RowGuard guard{m_rowGuardp, rowCondp, false};
            if (rowCondp) m_rowGuardp = &guard;
            VL_RESTORER(m_conditionp);
            m_conditionp = nullptr;
            rhsp = VN_AS(iterateSubtreeReturnEdits(rhsp->backp() ? rhsp->unlinkFrBack() : rhsp),
                         NodeExpr);
            rhsCondp = m_conditionp;
        }
        if (thsp) {
            VL_RESTORER(m_rowGuardp);
            const RowGuard guard{m_rowGuardp, rowCondp, true};
            if (rowCondp) m_rowGuardp = &guard;
            VL_RESTORER(m_conditionp);
            m_conditionp = nullptr;
            thsp = VN_AS(iterateSubtreeReturnEdits(thsp->backp() ? thsp->unlinkFrBack() : thsp),
                         NodeExpr);
            thsCondp = m_conditionp;
        }

        if (rowCondp) VL_DO_DANGLING(rowCondp->deleteTree(), rowCondp);

        // A fixed subscript in a class handle path extends the solver name. Apply
        // the receiver's bounds check to the complete field, after its rand_mode
        // selects either that name or the stored value.
        if (lhsCondp && m_structSel && m_deferRandModeHoist && VN_IS(nodep, ArraySel)) {
            m_conditionp = m_conditionp ? new AstLogAnd{nodep->fileline(), m_conditionp, lhsCondp}
                                        : lhsCondp;
            lhsCondp = nullptr;
        }

        AstNodeExpr* argsp = nullptr;
        for (string::iterator pos = smtExpr.begin(); pos != smtExpr.end(); ++pos) {
            if (pos[0] == '%') {
                ++pos;
                switch (pos[0]) {
                case '%': break;
                case 'l':
                    pos[0] = 's';
                    UASSERT_OBJ(lhsp, nodep, "emitSMT() references undef node");
                    argsp = AstNode::addNext(argsp, wrapWithCond(lhsp, lhsCondp, lhsWidth));
                    lhsp = nullptr;
                    break;
                case 'r':
                    pos[0] = 's';
                    UASSERT_OBJ(rhsp, nodep, "emitSMT() references undef node");
                    argsp = AstNode::addNext(argsp, wrapWithCond(rhsp, rhsCondp, rhsWidth));
                    rhsp = nullptr;
                    break;
                case 't':
                    pos[0] = 's';
                    UASSERT_OBJ(thsp, nodep, "emitSMT() references undef node");
                    argsp = AstNode::addNext(argsp, wrapWithCond(thsp, thsCondp, thsWidth));
                    thsp = nullptr;
                    break;
                default: nodep->v3fatalSrc("Unknown emitSMT format code: %" << pos[0]); break;
                }
            }
        }
        UASSERT_OBJ(!lhsp, nodep, "Missing emitSMT %l for " << lhsp);
        UASSERT_OBJ(!rhsp, nodep, "Missing emitSMT %r for " << rhsp);
        UASSERT_OBJ(!thsp, nodep, "Missing emitSMT %t for " << thsp);
        AstSFormatF* const newp = new AstSFormatF{nodep->fileline(), smtExpr, false, argsp};

        nodep->replaceWith(newp);
        VL_DO_DANGLING(pushDeletep(nodep), nodep);
        return newp;
    }

    AstNodeExpr* editSingle(FileLine* fl, AstNode* itemsp) {
        if (!itemsp) return nullptr;

        VL_RESTORER(m_wantSingle);
        m_wantSingle = true;

        {
            AstBegin* const tempp = SmtUtil::newItemsHolderp(fl, itemsp->unlinkFrBackWithNext());
            VL_DO_DANGLING(iterateAndNextNull(tempp->declsp()), itemsp);
            itemsp = tempp->declsp();
            if (itemsp) itemsp->unlinkFrBackWithNext();
            VL_DO_DANGLING(tempp->deleteTree(), tempp);
        }
        if (!itemsp) return nullptr;

        AstNodeExpr* const exprsp = VN_CAST(itemsp, NodeExpr);
        UASSERT_OBJ(exprsp, itemsp, "Single not expression?");

        if (!exprsp->nextp()) return exprsp;

        std::ostringstream fmt;
        fmt << "(bvand";
        for (AstNode* itemp = exprsp; itemp; itemp = itemp->nextp()) fmt << " %s";
        fmt << ')';
        return new AstSFormatF{fl, fmt.str(), false, exprsp};
    }

    static AstNodeExpr* newSel(FileLine* fl, AstNodeExpr* arrayp, AstNodeExpr* idxp,
                               bool fromBack = false) {
        // similar to V3WidthSel.cpp
        // skipRefp() unwraps typedef wrappers (AstRefDType) so the dtype kind
        // checks below recognize types spelled as `typedef <scalar> <name>[$]`.
        AstNodeDType* const arrDtp = arrayp->dtypep()->skipRefp();
        AstNodeExpr* selp = nullptr;
        if (VN_IS(arrDtp, DynArrayDType))
            selp = new AstDynArraySel{fl, arrayp, idxp};
        else if (VN_IS(arrDtp, QueueDType))
            selp = new AstQueueSel{fl, arrayp, idxp, fromBack};
        else if (VN_IS(arrDtp, UnpackArrayDType))
            selp = new AstArraySel{fl, arrayp, idxp};
        else if (VN_IS(arrDtp, AssocArrayDType))
            selp = new AstAssocSel{fl, arrayp, idxp};
        else if (VN_IS(arrDtp, WildcardArrayDType))
            selp = new AstWildcardSel{fl, arrayp, idxp};
        UASSERT_OBJ(selp, arrayp, "Selecting from non-array?");
        return selp;
    }

    // Extend a solver array index to at least 32 bits for its bounds check
    static AstNodeExpr* newIndex32p(AstNodeExpr* indexp) {
        // A std::randomize() argument is referenced with write access
        indexp->foreach([](AstNodeVarRef* refp) { refp->access(VAccess::READ); });
        if (indexp->width() >= 32) return indexp;
        FileLine* const fl = indexp->fileline();
        const bool rand = indexp->user1();
        AstNodeExpr* const newp = indexp->isSigned()
                                      ? static_cast<AstNodeExpr*>(new AstExtendS{fl, indexp, 32})
                                      : static_cast<AstNodeExpr*>(new AstExtend{fl, indexp, 32});
        newp->user1(rand);
        return newp;
    }
    // Only the final integral field can be formatted as a solver bit vector.
    static bool hasIntegralField(const AstNodeSel* selp) {
        const AstNodeExpr* fieldp = selp;
        while (const auto* const parentp = VN_CAST(fieldp->backp(), StructSel)) fieldp = parentp;
        return fieldp != selp && fieldp->dtypep()->skipRefp()->isIntegralOrPacked();
    }
    // True if nodep selects an element of a state queue or dynamic array with a random index
    static bool isStateSelRandIndex(const AstNodeExpr* nodep) {
        if (!VN_IS(nodep, DynArraySel) && !VN_IS(nodep, QueueSel)) return false;
        const AstNodeSel* const selp = VN_AS(nodep, NodeSel);
        return !selp->fromp()->user1() && selp->dtypep()->skipRefp()->isIntegralOrPacked()
               && selp->bitp()->user1();
    }
    static const AstNodeExpr* fixedArrayBasep(const AstArraySel* selp) {
        const AstNodeExpr* basep = selp->fromp();
        while (const AstArraySel* const innerp = VN_CAST(basep, ArraySel)) basep = innerp->fromp();
        return basep;
    }
    static bool isArrayReduction(VCMethod method) {
        return method == VCMethod::ARRAY_R_SUM || method == VCMethod::ARRAY_R_PRODUCT
               || method == VCMethod::ARRAY_R_AND || method == VCMethod::ARRAY_R_OR
               || method == VCMethod::ARRAY_R_XOR;
    }
    // Before a reduction is expanded, an iterator value inherits random dependence
    // from its own array. Its position and values of state arrays are native.
    static bool isSolverOperand(const AstNodeExpr* exprp) {
        if (exprp->user1()) return true;
        return exprp->exists([](const AstLambdaArgRef* refp) {
            if (refp->index()) return false;
            const AstWith* const withp = V3Randomize::lambdaScopep(refp);
            if (!withp) return false;
            const AstCMethodHard* const methodp = VN_CAST(withp->backp(), CMethodHard);
            return methodp && isArrayReduction(methodp->method())
                   && isSolverOperand(methodp->fromp());
        });
    }
    // New condition that the random indices of state array selects under nodep are in
    // bounds, or nullptr if there is no such select. A select in a branch that is not
    // taken, or under an implication that does not hold, is not checked.
    static AstNodeExpr* newIndexValidp(AstNodeExpr* nodep) {
        FileLine* const fl = nodep->fileline();
        const auto mark = [](AstNodeExpr* exprp) {
            exprp->dtypeSetBit();
            exprp->user1(true);
            return exprp;
        };
        const auto join = [&](AstNodeExpr* ap, AstNodeExpr* bp) -> AstNodeExpr* {
            if (!ap || !bp) return ap ? ap : bp;
            return mark(new AstLogAnd{fl, ap, bp});
        };
        if (AstCond* const condp = VN_CAST(nodep, Cond)) {
            AstNodeExpr* thenp = newIndexValidp(condp->thenp());
            AstNodeExpr* elsep = newIndexValidp(condp->elsep());
            AstNodeExpr* validp = nullptr;
            if (thenp || elsep) {
                if (!thenp) thenp = new AstConst{fl, AstConst::BitTrue{}};
                if (!elsep) elsep = new AstConst{fl, AstConst::BitTrue{}};
                validp = mark(new AstCond{fl, condp->condp()->cloneTree(false), thenp, elsep});
            }
            return join(newIndexValidp(condp->condp()), validp);
        }
        if (VN_IS(nodep, LogIf) || VN_IS(nodep, LogAnd) || VN_IS(nodep, LogOr)) {
            // IEEE 1800-2023 11.3.5: the RHS may be skipped. The LHS is always evaluated.
            AstNodeBiop* const opp = VN_AS(nodep, NodeBiop);
            AstNodeExpr* validp = newIndexValidp(opp->rhsp());
            if (validp) {
                AstNodeExpr* const lhs = opp->lhsp()->cloneTree(false);
                if (VN_IS(nodep, LogOr))
                    validp = mark(new AstLogOr{fl, lhs, validp});
                else
                    validp = mark(new AstLogIf{fl, lhs, validp});
            }
            return join(newIndexValidp(opp->lhsp()), validp);
        }
        AstNodeExpr* validp = nullptr;
        const AstNodeSel* const elemSelp = VN_CAST(nodep, NodeSel);
        if (isStateSelRandIndex(nodep)
            || ((VN_IS(nodep, DynArraySel) || VN_IS(nodep, QueueSel)) && elemSelp->bitp()->user1()
                && hasIntegralField(elemSelp))) {
            const AstNodeSel* const selp = elemSelp;
            AstCMethodHard* const sizep
                = new AstCMethodHard{fl, selp->fromp()->cloneTree(false), VCMethod::DYN_SIZE};
            sizep->dtypeSetInt();
            // Unsigned, so a negative index is out of bounds
            AstNodeExpr* const indexp = newIndex32p(selp->bitp()->cloneTree(false));
            validp
                = mark(new AstLt{fl, indexp,
                                 indexp->width() > 32 ? new AstExtend{fl, sizep, indexp->width()}
                                                      : static_cast<AstNodeExpr*>(sizep)});
        }
        if (const AstArraySel* const selp = VN_CAST(nodep, ArraySel)) {
            // The receiver of a state field can be a rand handle. Only a subscript
            // that depends on a solver value needs a solver bounds constraint.
            if (isSolverOperand(selp->bitp())
                && (selp->fromp()->dtypep()->elemDTypep()->isIntegralOrPacked()
                    || hasIntegralField(selp))
                && V3Randomize::isRandomIndex(selp->bitp())) {
                AstNodeExpr* const indexp = newIndex32p(selp->bitp()->cloneTree(false));
                const uint32_t count = VN_AS(selp->fromp()->dtypep()->skipRefp(), UnpackArrayDType)
                                           ->elementsConst();
                AstConst* const sizep
                    = new AstConst{fl, AstConst::WidthedValue{}, indexp->width(), count};
                validp = mark(new AstLt{fl, indexp, sizep});
            }
        }
        if (const AstCMethodHard* const methodp = VN_CAST(nodep, CMethodHard)) {
            const AstWith* const withp = methodp->withp();
            if (withp && isArrayReduction(methodp->method())) {
                // Check each evaluated iterator body in its own element scope.
                if (AstNodeExpr* const guardp = newIndexValidp(VN_AS(withp->exprp(), NodeExpr))) {
                    AstWith* const eachp
                        = new AstWith{fl, withp->indexArgRefp()->cloneTree(false),
                                      withp->valueArgRefp()->cloneTree(false), guardp};
                    eachp->dtypeSetBit();
                    AstCMethodHard* const allp = new AstCMethodHard{
                        fl, methodp->fromp()->cloneTreePure(false), VCMethod::ARRAY_R_AND};
                    allp->withp(eachp);
                    validp = join(validp, mark(allp));
                }
            }
        }
        for (AstNode* const childp :
             {nodep->op1p(), nodep->op2p(), nodep->op3p(), nodep->op4p()}) {
            for (AstNode* itemp = childp; itemp; itemp = itemp->nextp()) {
                if (AstNodeExpr* const exprp = VN_CAST(itemp, NodeExpr)) {
                    validp = join(validp, newIndexValidp(exprp));
                }
            }
        }
        return validp;
    }

    // Convert expression to target width using extend or truncate as needed
    static AstNodeExpr* adjustWidth(FileLine* fl, AstNodeExpr* exprp, int targetWidth,
                                    VSigning targetSigning) {
        const int exprWidth = exprp->width();
        if (targetWidth > exprWidth) {
            // Extend to match target width
            AstNodeExpr* const resultp = new AstExtend{fl, exprp, targetWidth};
            resultp->dtypeChgSigned(targetSigning);
            return resultp;
        } else if (targetWidth < exprWidth) {
            // Truncate to match target width
            AstNodeExpr* const resultp = new AstSel{fl, exprp, 0, targetWidth};
            resultp->dtypeChgSigned(targetSigning);
            return resultp;
        } else {
            // Width already matches
            return exprp;
        }
    }

    // Clone exprp with references to function locals replaced by their values
    static AstNodeExpr* cloneSubstLocals(AstNodeExpr* exprp,
                                         const std::map<const AstVar*, AstNodeExpr*>& values) {
        AstNodeExpr* newp = exprp->cloneTreePure(false);
        if (const AstVarRef* const refp = VN_CAST(newp, VarRef)) {
            const auto it = values.find(refp->varp());
            if (it == values.end()) return newp;
            VL_DO_DANGLING(newp->deleteTree(), newp);
            return it->second->cloneTreePure(false);
        }
        newp->foreach([&](AstVarRef* refp) {
            const auto it = values.find(refp->varp());
            if (it == values.end()) return;
            refp->replaceWith(it->second->cloneTreePure(false));
            VL_DO_DANGLING(refp->deleteTree(), refp);
        });
        return newp;
    }

    // LinkJump expresses return as an assignment followed by a jump to the function exit.
    // Work back from that exit, substituting assignments to automatic locals. Each arm of
    // an if starts with the same continuation, so both early returns and fallthrough work.
    static bool branchReturnExpr(AstNode* stmtp, AstVar* retp, AstJumpBlock* exitp,
                                 AstNodeExpr*& resultp) {
        const auto pure = [retp](AstNodeExpr* exprp) {
            return !exprp->exists([retp](AstNode* nodep) {
                if (const AstVarRef* const refp = VN_CAST(nodep, VarRef)) {
                    return refp->varp() != retp && !refp->varp()->isFuncLocal();
                }
                return !nodep->isPure() || VN_IS(nodep, NodeFTaskRef);
            });
        };
        std::vector<AstNode*> stmts;
        for (; stmtp; stmtp = stmtp->nextp()) stmts.push_back(stmtp);
        for (auto it = stmts.rbegin(); it != stmts.rend(); ++it) {
            AstNode* const nodep = *it;
            if (const AstJumpGo* const jumpp = VN_CAST(nodep, JumpGo)) {
                if (jumpp->blockp() != exitp) return false;
                if (resultp) VL_DO_DANGLING(resultp->deleteTree(), resultp);
                resultp = new AstVarRef{nodep->fileline(), retp, VAccess::READ};
            } else if (AstAssign* const assignp = VN_CAST(nodep, Assign)) {
                const AstVarRef* const refp = VN_CAST(assignp->lhsp(), VarRef);
                if (!refp || (refp->varp() != retp && !refp->varp()->isFuncLocal())) return false;
                if (VN_IS(assignp->rhsp(), CReset))
                    continue;  // Unassigned reads are rejected below
                if (!pure(assignp->rhsp())) return false;
                if (resultp) {
                    AstNodeExpr* const nextp
                        = cloneSubstLocals(resultp, {{refp->varp(), assignp->rhsp()}});
                    VL_DO_DANGLING(resultp->deleteTree(), resultp);
                    resultp = nextp;
                }
            } else if (AstIf* const ifp = VN_CAST(nodep, If)) {
                if (!pure(ifp->condp())) return false;
                AstNodeExpr* thenp = resultp ? resultp->cloneTreePure(false) : nullptr;
                if (!branchReturnExpr(ifp->thensp(), retp, exitp, thenp)
                    || !branchReturnExpr(ifp->elsesp(), retp, exitp, resultp) || !thenp
                    || !resultp) {
                    if (thenp) VL_DO_DANGLING(thenp->deleteTree(), thenp);
                    return false;
                }
                resultp = new AstCond{ifp->fileline(), ifp->condp()->cloneTreePure(false), thenp,
                                      resultp};
                resultp->dtypeFrom(retp);
            } else if (AstBegin* const beginp = VN_CAST(nodep, Begin)) {
                if (beginp->declsp() || !branchReturnExpr(beginp->stmtsp(), retp, exitp, resultp))
                    return false;
            } else if (AstInitialAutomaticStmt* const initp
                       = VN_CAST(nodep, InitialAutomaticStmt)) {
                if (!branchReturnExpr(initp->stmtsp(), retp, exitp, resultp)) return false;
            } else {
                return false;
            }
            // Inlining both continuations can grow exponentially for successive branches.
            if (resultp && resultp->isLargerThan(v3Global.opt.unrollStmts())) return false;
        }
        return true;
    }

    // Return a new expression for the return value of a simple function in terms of its
    // ports, or nullptr if too complex.
    AstNodeExpr* extractReturnExpr(AstFunc* funcp) {
        AstVar* const retVarp = funcp->fvarp();
        if (!retVarp) return nullptr;
        if (funcp->exists([](const AstIf*) { return true; })) {
            // The solver cannot replace a dynamically dispatched call with one fixed body.
            if (m_hiddenFunctions.count(funcp)) return nullptr;
            for (AstNode* const declp : funcp->declspList()) {
                const AstVar* const varp = VN_CAST(declp, Var);
                if (!varp
                    || (varp != retVarp && !varp->isInput()
                        && (!varp->isFuncLocal() || varp->isIO() || varp->lifetime().isStatic())))
                    return nullptr;
            }
            AstJumpBlock* const blockp = VN_CAST(funcp->stmtsp(), JumpBlock);
            if (!blockp || blockp->nextp()) return nullptr;
            AstNodeExpr* resultp = nullptr;
            if (!branchReturnExpr(blockp->stmtsp(), retVarp, blockp, resultp)
                || (resultp && resultp->exists([](const AstVarRef* refp) {
                       return !refp->varp()->isInput();
                   }))) {
                if (resultp) VL_DO_CLEAR(resultp->deleteTree(), resultp = nullptr);
            }
            return resultp;
        }
        // In straight-line code the last assignment supplies the result after initialization.
        const auto isLocal
            = [](const AstVar* varp) { return varp->isFuncLocal() && !varp->isIO(); };
        std::map<const AstVar*, AstNodeExpr*> localValues;  // Values of assigned locals
        AstNodeExpr* retExprp = nullptr;
        int assignCount = 0;
        bool simple = true;
        funcp->foreach([&](AstAssign* assignp) {
            AstVarRef* const lhsp = VN_CAST(assignp->lhsp(), VarRef);
            if (!lhsp) {
                // Substitution tracks whole variables. A partial write invalidates that value.
                simple = false;
                return;
            }
            const AstVar* const varp = lhsp->varp();
            if (varp == retVarp) {
                ++assignCount;
            } else if (!isLocal(varp) || VN_IS(assignp->rhsp(), CReset)) {
                return;
            }
            AstNodeExpr* const valuep = cloneSubstLocals(assignp->rhsp(), localValues);
            AstNodeExpr*& slotr = varp == retVarp ? retExprp : localValues[varp];
            if (slotr) VL_DO_DANGLING(slotr->deleteTree(), slotr);
            slotr = valuep;
        });
        // Simple function: initializer + return (2) or just return (1)
        simple = simple && retExprp && assignCount <= 2;
        // Locals are evaluated as straight-line code, and must be assigned before read
        if (simple && !localValues.empty()) {
            simple = !funcp->exists([](const AstLoop*) {
                return true;
            }) && !retExprp->exists([&](const AstVarRef* refp) { return isLocal(refp->varp()); });
        }
        for (const auto& it : localValues) it.second->deleteTree();
        if (!simple && retExprp) VL_DO_CLEAR(retExprp->deleteTree(), retExprp = nullptr);
        return retExprp;
    }

    // Bottom-up user1 propagation on inlined expression tree
    void propagateUser1InlineRecurse(AstNodeExpr* nodep) {
        // A substituted actual carries its call-site mark, including for std::randomize.
        // An unpassed property in the function body is state even if declared rand.
        if (const AstVarRef* const refp = VN_CAST(nodep, VarRef)) {
            if (m_argumentValues.count(refp->varp())) nodep->user1(true);
            return;
        }
        if (nodep->user1()) return;
        if (VN_IS(nodep, Const)) {
            nodep->user1(false);
            return;
        }
        bool anyChild = false;
        if (AstNodeFTaskRef* const callp = VN_CAST(nodep, NodeFTaskRef)) {
            for (AstArg* argp = callp->argsp(); argp; argp = VN_AS(argp->nextp(), Arg)) {
                if (!argp->exprp()) continue;
                propagateUser1InlineRecurse(argp->exprp());
                anyChild |= argp->exprp()->user1() != 0;
            }
        }
        if (AstNodeExpr* const cp = VN_CAST(nodep->op1p(), NodeExpr)) {
            propagateUser1InlineRecurse(cp);
            anyChild |= cp->user1() != 0;
        }
        if (AstNodeExpr* const cp = VN_CAST(nodep->op2p(), NodeExpr)) {
            propagateUser1InlineRecurse(cp);
            anyChild |= cp->user1() != 0;
        }
        if (AstNodeExpr* const cp = VN_CAST(nodep->op3p(), NodeExpr)) {
            propagateUser1InlineRecurse(cp);
            anyChild |= cp->user1() != 0;
        }
        if (AstNodeExpr* const cp = VN_CAST(nodep->op4p(), NodeExpr)) {
            propagateUser1InlineRecurse(cp);
            anyChild |= cp->user1() != 0;
        }
        nodep->user1(anyChild);
    }

    // Prepend the bucket preamble statements from lowerDistConstraints to the
    // statements that will become the body of the generated AstForeach, so the per-element
    // bucket draw is evaluated in the same scope as its references.
    static AstNodeStmt* prependDistPreamble(AstConstraintForeach* nodep, AstNodeStmt* bodyp) {
        if (!nodep->precondsp()) return bodyp;
        AstNodeStmt* const preamblep = nodep->precondsp()->unlinkFrBackWithNext();
        preamblep->addNext(bodyp);
        return preamblep;
    }

    // Constraint text over the elements of an array is built at run time, by a loop
    // appending to a string variable.

    // Variable the text is built in
    static AstVar* newTextVarp(AstNode* nodep) {
        AstVar* const varp = new AstVar{nodep->fileline(), VVarType::BLOCKTEMP, "__Vtext",
                                        nodep->findStringDType()};
        varp->lifetime(VLifetime::AUTOMATIC_EXPLICIT);
        return varp;
    }
    // Statement appending 'exprp' to the text in 'varp'
    static AstStmtExpr* newTextAppendp(FileLine* flp, AstVar* varp, AstNodeExpr* exprp) {
        AstCFuncHard* const callp = new AstCFuncHard{flp, VCFunction::STRING_APPEND,
                                                     new AstVarRef{flp, varp, VAccess::READWRITE}};
        callp->addPinsp(exprp);
        callp->dtypeSetVoid();
        return callp->makeStmt();
    }
    // Statement appending a space and the term 'termp' to the text in 'varp'
    static AstStmtExpr* newTermAppendp(FileLine* flp, AstVar* varp, AstNodeExpr* termp) {
        return newTextAppendp(
            flp, varp, new AstConcatN{flp, new AstConst{flp, AstConst::String{}, " "}, termp});
    }
    // The SMT operator 'op' applied to the terms in 'varp', or 'emptyValue' if there are none
    static AstCond* newTextApplyp(FileLine* flp, AstVar* varp, const std::string& op,
                                  const std::string& emptyValue, const std::string& seed = "") {
        AstNodeExpr* const isEmptyp = new AstEqN{flp, new AstVarRef{flp, varp, VAccess::READ},
                                                 new AstConst{flp, AstConst::String{}, ""}};
        const std::string prefix = seed.empty() ? "(" + op : "(" + op + " " + seed;
        AstNodeExpr* const openp
            = new AstConcatN{flp, new AstConst{flp, AstConst::String{}, prefix},
                             new AstVarRef{flp, varp, VAccess::READ}};
        AstNodeExpr* const appliedp
            = new AstConcatN{flp, openp, new AstConst{flp, AstConst::String{}, ")"}};
        return new AstCond{flp, isEmptyp, new AstConst{flp, AstConst::String{}, emptyValue},
                           appliedp};
    }
    // The text 'resultp', after 'foreachp' built it in 'varp', starting from 'init'
    AstSFormatF* newTextBuildp(FileLine* flp, AstVar* varp, const std::string& init,
                               AstForeach* foreachp, AstNodeExpr* resultp,
                               AstNodeStmt* setupp = nullptr) {
        AstBegin* const blockp
            = new AstBegin{flp, m_uniqueNames.get("__VrandBlock"), nullptr, true};
        blockp->addDeclsp(varp);
        blockp->addStmtsp(new AstAssign{flp, new AstVarRef{flp, varp, VAccess::WRITE},
                                        new AstConst{flp, AstConst::String{}, init}});
        if (setupp) blockp->addStmtsp(setupp);
        blockp->addStmtsp(foreachp);
        return new AstSFormatF{flp, "%s", false, new AstExprStmt{flp, blockp, resultp}};
    }

    // True if the statement references an index variable of an enclosing
    // constraint-foreach. Such a statement must stay inside the loop body; hoisting
    // it out leaves a dangling reference once task inlining deletes the index.
    bool referencesForeachIdx(const AstNode* nodep) const {
        if (m_foreachIdxVars.empty()) return false;
        return nodep->exists(
            [&](const AstVarRef* refp) { return m_foreachIdxVars.count(refp->varp()) != 0; });
    }

    AstBegin* newInitBlockp(AstNodeFTask* const taskp) const {
        AstBegin* const blockp = new AstBegin{
            taskp->fileline(), m_uniqueNames.get("__Vconstraint_init"), nullptr, true};
        taskp->addStmtsp(blockp);
        if (m_nativeBlocksp && taskp != m_constrSetupTaskp) m_nativeBlocksp->push_back(blockp);
        return blockp;
    }

    // Place a solver-registration statement: into the enclosing foreach body when it
    // references an enclosing foreach index (so it is not hoisted out of the index's
    // scope), otherwise into the init block.
    void addRegistrationStmt(AstNodeStmt* const stmtp, AstBegin* const initp) {
        if (m_foreachBodyp && referencesForeachIdx(stmtp)) {
            // Appending to the body mid-iteration is safe: visit(AstNodeStmt) is a
            // no-op so the appended node is not re-processed, and prependDistPreamble()
            // correctly keeps it as a loop-body statement.
            m_foreachBodyp->addDeclsp(stmtp);
        } else {
            initp->addStmtsp(stmtp);
        }
    }

    // Create SFormatF for array dereference inside solver
    AstSFormatF* createSolverArrDerefp(FileLine* const fl, AstNodeExpr* const arrExprp,
                                       AstNodeExpr* const idxExprp) {
        AstNodeExpr* const argsp = AstNode::addNext(arrExprp, idxExprp);
        AstSFormatF* const formatp = new AstSFormatF{fl, "(select %s %s)", false, argsp};
        return formatp;
    }

    AstNodeExpr* newMemberModeRead(AstVar* const varp, AstMemberRef* const memberRefp,
                                   const RandomizeMode& randMode, bool useCurrent = false) const {
        // A static's rand_mode is held by its class, a member's by its object
        AstNodeExpr* randModeArrayp = newStaticRandModeRefp(varp);
        if (!randModeArrayp && memberRefp) {
            UASSERT_OBJ(!varp->lifetime().isStatic(), varp, "No static rand_mode array");
            AstNodeModule* const varClassp = VN_AS(varp->user2p(), NodeModule);
            if (AstVar* const subRandModeVarp = RandModeVars::randModeVarp(varClassp)) {
                AstNodeExpr* const parentAccessp = memberRefp->fromp()->cloneTree(false);
                AstMemberRef* const randModeRefp
                    = new AstMemberRef{varp->fileline(), parentAccessp, subRandModeVarp};
                randModeRefp->dtypep(subRandModeVarp->dtypep());
                randModeArrayp = randModeRefp;
            }
        }
        if (!randModeArrayp && useCurrent) {
            UASSERT_OBJ(m_randModeVarp, varp, "No rand_mode array for current class");
            randModeArrayp
                = new AstVarRef{varp->fileline(), VN_AS(m_randModeVarp->user2p(), NodeModule),
                                m_randModeVarp, VAccess::READ};
        }
        if (randModeArrayp) {
            AstDynArraySel* const atp = new AstDynArraySel{
                varp->fileline(), randModeArrayp, new AstConst{varp->fileline(), randMode.index}};
            atp->dtypeSetUInt32();
            return atp;
        }
        return nullptr;
    }

    // Read rand_mode from each owner along a selected member path.
    AstNodeExpr* enabledMemberPath(AstNodeExpr* pathp) {
        FileLine* const fl = pathp->fileline();
        AstNodeExpr* gatep = nullptr;
        do {
            if (AstNodeSel* const selp = VN_CAST(pathp, NodeSel)) {
                pathp = selp->fromp();
                continue;
            }
            AstMemberRef* const partp = VN_CAST(pathp, MemberRef);
            AstVarRef* const refp = VN_CAST(pathp, VarRef);
            if (!partp && !refp) break;
            AstVar* const varp = partp ? partp->varp() : refp->varp();
            const RandomizeMode mode = {.asUQuad = varp->user1()};
            if (varp->rand().isRandomizable() && mode.usesMode) {
                AstNodeExpr* const bitp = newMemberModeRead(varp, partp, mode, true);
                gatep = gatep ? new AstLogAnd{fl, gatep, bitp} : bitp;
            }
            pathp = partp ? partp->fromp() : nullptr;
        } while (pathp);
        return gatep;
    }
    AstNodeStmt* newFrozenFieldPin(AstMemberRef* memberp, AstNodeExpr* namep) const {
        // Pin the actual field value so the parent solve also checks constraints
        // that mention a disabled field through another reference.
        AstVar* const varp = memberp->varp();
        const RandomizeMode mode = {.asUQuad = varp->user1()};
        if (!mode.usesMode || !memberp->dtypep()->skipRefp()->isIntegralOrPacked()) return nullptr;
        AstNodeExpr* const modep = newMemberModeRead(varp, memberp, mode);
        if (!modep) return nullptr;
        FileLine* const fl = memberp->fileline();
        AstCStmt* const pinp = new AstCStmt{fl};
        pinp->add(
            new AstVarRef{fl, VN_CAST(m_genp->user2p(), NodeModule), m_genp, VAccess::READWRITE});
        pinp->add(".hard(");
        pinp->add(new AstSFormatF{
            fl, "(__Vbv (= %s %s))", false,
            AstNode::addNext(namep->cloneTree(false), getConstFormat(memberp->cloneTree(false)))});
        pinp->add(", {});");
        return new AstIf{fl, new AstLogNot{fl, modep}, pinp};
    }

    AstIf* newRandModeUpdate(FileLine* const fl, AstNodeExpr* const enabledp,
                             AstNodeExpr* const nameExprp) const {
        // rand_mode ON: clear disabled state
        AstCMethodHard* const enablep = new AstCMethodHard{
            fl, new AstVarRef{fl, VN_AS(m_genp->user2p(), NodeModule), m_genp, VAccess::READWRITE},
            VCMethod::RANDOMIZER_CLEAR_VAR_DISABLED};
        enablep->dtypeSetVoid();
        nameExprp->dtypeSetString();
        enablep->addPinsp(nameExprp);
        // rand_mode OFF: set disabled state
        AstCMethodHard* const disablep = new AstCMethodHard{
            fl, new AstVarRef{fl, VN_AS(m_genp->user2p(), NodeModule), m_genp, VAccess::READWRITE},
            VCMethod::RANDOMIZER_SET_VAR_DISABLED};
        disablep->dtypeSetVoid();
        AstNodeExpr* const disnp = nameExprp->cloneTree(false);
        disablep->addPinsp(disnp);
        return new AstIf{fl, enabledp, enablep->makeStmt(), disablep->makeStmt()};
    }
    void setRandMode(AstVar* const varp, AstMemberRef* const memberRefp,
                     const std::string& smtName, const RandomizeMode& randMode,
                     AstBegin* const initp) {
        if (AstNodeExpr* const enabledp = newMemberModeRead(varp, memberRefp, randMode)) {
            AstNodeExpr* const namep
                = m_nestedAccessp ? m_nestedAccessp->cloneName()
                                  : new AstSFormatF{varp->fileline(), smtName, false, nullptr};
            addRegistrationStmt(newRandModeUpdate(varp->fileline(), enabledp, namep), initp);
        }
    }

    // Bind every solver spelling of a class field to the same object's cycle.
    AstNodeExpr* newRandcHistoryRef(AstVar* const varp, AstMemberRef* const memberRefp) const {
        AstClass* const ownerp = VN_CAST(varp->user2p(), Class);
        if (!ownerp || !varp->dtypeSkipRefp()->isIntegralOrPacked()) return nullptr;
        FileLine* const fl = varp->fileline();
        const std::string name = "__Vrandc_history_" + varp->name();
        AstVar* historyp = VN_CAST(m_memberMap.findMember(ownerp, name), Var);
        if (!historyp) {
            AstCDType* const dtypep = new AstCDType{fl, "std::set<std::string>"};
            v3Global.rootp()->typeTablep()->addTypesp(dtypep);
            historyp = new AstVar{fl, VVarType::MEMBER, name, dtypep};
            historyp->isInternal(true);
            historyp->lifetime(varp->lifetime());
            historyp->user2p(ownerp);
            ownerp->addMembersp(historyp);
            m_memberMap.insert(ownerp, historyp);
        }
        if (memberRefp && !varp->lifetime().isStatic()) {
            AstMemberRef* const refp
                = new AstMemberRef{fl, memberRefp->fromp()->cloneTree(false), historyp};
            refp->access(VAccess::READWRITE);
            return refp;
        }
        return new AstVarRef{fl, ownerp, historyp, VAccess::READWRITE};
    }

    AstNodeStmt* newMarkRandc(AstVar* const varp, AstMemberRef* const memberRefp,
                              AstNodeExpr* const namep) const {
        AstNodeExpr* const historyp = newRandcHistoryRef(varp, memberRefp);
        AstCMethodHard* const markp = new AstCMethodHard{
            varp->fileline(),
            new AstVarRef{varp->fileline(), VN_AS(m_genp->user2p(), NodeModule), m_genp,
                          VAccess::READWRITE},
            historyp ? VCMethod::RANDOMIZER_MARK_MEMBER_RANDC : VCMethod::RANDOMIZER_MARK_RANDC};
        markp->dtypeSetVoid();
        markp->addPinsp(namep);
        if (historyp) markp->addPinsp(historyp);
        return markp->makeStmt();
    }

    void markRandc(AstVar* const varp, AstMemberRef* const memberRefp, const std::string& smtName,
                   AstBegin* const initp) {
        AstNodeExpr* const namep
            = m_nestedAccessp ? m_nestedAccessp->cloneName()
                              : new AstSFormatF{varp->fileline(), smtName, false, nullptr};
        namep->dtypeSetString();
        addRegistrationStmt(newMarkRandc(varp, memberRefp, namep), initp);
    }

    AstNodeModule* getLeftmostVarModulep(AstMemberRef* const memberRefp,
                                         AstVar* const varp) const {
        if (memberRefp) {
            // For memberRefp, find the leftmost varref to get the class
            AstNode* leftMostNodep = memberRefp->fromp();
            while (AstMemberRef* const nestedMemberRefp = VN_CAST(leftMostNodep, MemberRef)) {
                leftMostNodep = nestedMemberRefp->fromp();
            }
            if (AstNodeVarRef* const rootVarRefp = VN_CAST(leftMostNodep, NodeVarRef)) {
                return VN_AS(rootVarRefp->varp()->user2p(), NodeModule);
            }
            return VN_AS(memberRefp->user2p(), NodeModule);
        }
        return VN_AS(varp->user2p(), NodeModule);
    }
    // A static member of a class neither base nor derived of this class, e.g. of a rand
    // sub-object, so not of this object
    bool isForeignStatic(const AstVar* varp) const {
        const AstClass* const declClassp = VN_CAST(varp->user2p(), Class);
        return m_classp && varp->lifetime().isStatic() && declClassp
               && !AstClass::isClassRelated(m_classp, declClassp);
    }

    AstBegin* getInitp(AstVar* const varp, const bool memberref, const bool structSel,
                       AstNodeModule* const classp) const {
        if (m_inlineInitBlockp) return m_inlineInitBlockp;
        // Only this class's solver handles a foreign static; its own class still randomizes it
        if (!isForeignStatic(varp)) varp->user3(true);
        // The constraint setup task is also called by derived classes
        // and by 'randomize() with' through a base class handle
        if (memberref && m_constrSetupTaskp) return newInitBlockp(m_constrSetupTaskp);
        if (memberref || structSel) {
            if (AstNodeFTask* const taskp = V3Randomize::findClassSolve(m_memberMap, classp)) {
                return newInitBlockp(taskp);
            }
            // Inherited rand members may belong to a base class
            // that has no randomize(); use the caller's function
            if (m_memberrefInitTaskp) return newInitBlockp(m_memberrefInitTaskp);
            classp->v3fatalSrc("No randomize() in class");
        } else {
            AstNodeFTask* const taskp = VN_AS(m_memberMap.findMember(classp, "new"), NodeFTask);
            UASSERT_OBJ(taskp, classp, "No new() in class");
            return newInitBlockp(taskp);
        }
        return nullptr;
    }

    void createWriteVarForClassFields(AstClass* const elemClassp, AstNodeExpr* const objectp,
                                      AstSFormatF* const objectNamep, AstVar* const varp,
                                      AstMemberRef* const arrayMemberp,
                                      AstIf* const ifNonNullp) const {
        FileLine* const fl = varp->fileline();
        for (const AstClass* cp = elemClassp; cp;
             cp = cp->extendsp() ? cp->extendsp()->classp() : nullptr) {
            for (AstNode* const mnodep : cp->memberspList()) {
                AstVar* const memberVarp = VN_CAST(mnodep, Var);
                if (!memberVarp || !memberVarp->rand().isRandomizable()) continue;
                // Other fields belong to the owning object's basic randomization.
                if (varp == m_receiverListp && !m_receiverFields.count(memberVarp)) continue;
                AstNodeDType* const memberDtp = memberVarp->dtypep()->skipRefp();
                AstNodeDType* const elementp = SmtUtil::arrayElementDTypep(memberDtp);
                if (VN_IS(memberDtp, ClassRefDType)
                    || (memberDtp->isNonPackedArray() && !elementp->isIntegralOrPacked()))
                    continue;
                const int memberWidth = elementp->width();
                const auto dimensions
                    = memberDtp->isNonPackedArray() ? memberDtp->dimensions(false).second : 0;

                AstMemberRef* const memberRefp
                    = new AstMemberRef{fl, objectp->cloneTree(false), memberVarp};

                AstCMethodHard* const writeVarp
                    = new AstCMethodHard{fl,
                                         new AstVarRef{fl, VN_AS(m_genp->user2p(), NodeModule),
                                                       m_genp, VAccess::READWRITE},
                                         VCMethod::RANDOMIZER_WRITE_OBJECT_VAR};
                writeVarp->dtypeSetVoid();
                writeVarp->addPinsp(memberRefp);
                writeVarp->addPinsp(
                    new AstConst{fl, AstConst::Unsized64{}, static_cast<uint64_t>(memberWidth)});
                AstSFormatF* const namep = new AstSFormatF{fl, "%s." + m_varNames.name(memberVarp),
                                                           false, objectNamep->cloneTree(false)};
                writeVarp->addPinsp(namep);
                writeVarp->addPinsp(
                    new AstConst{fl, AstConst::Unsized64{}, static_cast<uint64_t>(dimensions)});
                // rand_mode of the array applies to the members of its elements
                const RandomizeMode randMode = {.asUQuad = varp->user1()};
                if (randMode.usesMode && !arrayMemberp) {
                    writeVarp->addPinsp(new AstConst{fl, AstConst::Unsized64{}, randMode.index});
                }
                ifNonNullp->addThensp(writeVarp->makeStmt());
                if (memberVarp->isRandC()) {
                    ifNonNullp->addThensp(
                        newMarkRandc(memberVarp, memberRefp, namep->cloneTree(false)));
                }
                if (AstEnumDType* const dtp = enumElementDTypep(memberVarp->dtypep())) {
                    ifNonNullp->addThensp(
                        createEnumConstraint(fl, namep->cloneTree(false), dtp, m_genp)
                            ->makeStmt());
                }
                const RandomizeMode fieldMode = {.asUQuad = memberVarp->user1()};
                AstNodeExpr* enabledp = fieldMode.usesMode
                                            ? newMemberModeRead(memberVarp, memberRefp, fieldMode)
                                            : nullptr;
                if (randMode.usesMode && arrayMemberp) {
                    // A field of a sub-object is active only if its handle array is also active.
                    if (AstNodeExpr* const arrayModep
                        = newMemberModeRead(varp, arrayMemberp, randMode)) {
                        enabledp = enabledp ? new AstLogAnd{fl, arrayModep, enabledp} : arrayModep;
                    }
                }
                if (enabledp) {
                    ifNonNullp->addThensp(
                        newRandModeUpdate(fl, enabledp, namep->cloneTree(false)));
                }
                if (AstNodeStmt* const pinp = newFrozenFieldPin(memberRefp, namep)) {
                    ifNonNullp->addThensp(pinp);
                }
            }
        }
    }

    // Registration is hoisted out of the source constraint. A child field or
    // array is present only when every enclosing handle and downcast exists.
    AstBegin* guardReceiverPath(AstBegin* initp, const AstMemberRef* memberp) const {
        std::vector<AstNodeExpr*> handles;
        AstClass* declarerp = memberp ? VN_CAST(memberp->varp()->user2p(), Class) : nullptr;
        for (AstNodeExpr* p = memberp ? memberp->fromp() : nullptr; p;) {
            if (VN_IS(p->dtypep()->skipRefp(), ClassRefDType)) {
                if (AstNodeExpr* const narrowedp
                    = V3Randomize::narrowReceiver(m_memberMap, p, declarerp, true)) {
                    handles.push_back(narrowedp);
                }
                handles.push_back(p->cloneTree(false));
            }
            declarerp = nullptr;
            if (const AstMemberRef* const refp = VN_CAST(p, MemberRef)) {
                declarerp = VN_CAST(refp->varp()->user2p(), Class);
                p = refp->fromp();
            } else if (const AstMethodCall* const callp = VN_CAST(p, MethodCall)) {
                p = callp->fromp();
            } else if (const AstNodeSel* const selp = VN_CAST(p, NodeSel)) {
                p = selp->fromp();
            } else if (const AstCMethodHard* const methodp = VN_CAST(p, CMethodHard)) {
                p = methodp->fromp();
            } else {
                break;
            }
        }
        for (auto it = handles.rbegin(); it != handles.rend(); ++it) {
            AstNodeExpr* const handlep = *it;
            FileLine* const fl = handlep->fileline();
            AstBegin* const bodyp = new AstBegin{fl, "", nullptr, true};
            AstNodeExpr* const presentp
                = new AstNeq{fl, handlep, new AstConst{fl, AstConst::Null{}}};
            initp->addStmtsp(new AstIf{fl, presentp, bodyp});
            initp = bodyp;
        }
        return initp;
    }

    void createSolverArrayHandle(AstVar* const varp, AstClassRefDType* elemClassRefDtp,
                                 AstNodeModule* const classOrPackagep, const std::string& smtName,
                                 AstMemberRef* const memberRefp, AstBegin* initp) const {
        FileLine* const fl = varp->fileline();
        AstNodeModule* const varClassp = VN_AS(varp->user2p(), NodeModule);
        initp = guardReceiverPath(initp, memberRefp);
        AstNodeExpr* objectp = memberRefp;
        if (!objectp) {
            AstVarRef* const refp = new AstVarRef{fl, varClassp, varp, VAccess::READ};
            refp->classOrPackagep(classOrPackagep);
            objectp = refp;
        }
        if (memberRefp) {
            AstNodeExpr* const ownerp = memberRefp->fromp();
            AstClass* const declp = VN_CAST(varp->user2p(), Class);
            AstNodeExpr* const narrowedp
                = V3Randomize::narrowReceiver(m_memberMap, ownerp, declp, true);
            // foreach reads its receiver more than once. Keep the handle to the
            // original array so registration still writes back to its elements.
            AstVar* const ownerVarp
                = new AstVar{fl, VVarType::BLOCKTEMP, m_uniqueNames.get("__VarrayOwner"),
                             narrowedp ? narrowedp->dtypep() : ownerp->dtypep()};
            ownerVarp->funcLocal(true);
            initp->addDeclsp(ownerVarp);
            ownerp->replaceWith(new AstVarRef{fl, ownerVarp, VAccess::READ});
            initp->addStmtsp(new AstAssign{fl, new AstVarRef{fl, ownerVarp, VAccess::WRITE},
                                           narrowedp ? narrowedp : ownerp});
            if (narrowedp) VL_DO_DANGLING(ownerp->deleteTree(), ownerp);
        }
        const bool selected = varp == m_receiverListp;
        AstForeachHeader* const headerp
            = selected ? nullptr : new AstForeachHeader{fl, objectp->cloneTree(false), nullptr};
        AstSFormatF* objectNamep = new AstSFormatF{fl, smtName, false, nullptr};
        AstNodeDType* dtp = objectp->dtypep()->skipRefp();
        while (dtp->isNonPackedArray()) {
            const AstAssocArrayDType* const assocp = VN_CAST(dtp, AssocArrayDType);
            AstNodeDType* const keyp = assocp ? assocp->keyDTypep() : varp->findIntDType();
            AstNodeExpr* indexp;
            if (selected) {
                indexp = new AstVarRef{fl, m_classp, m_receiverSlotp, VAccess::READ};
            } else {
                AstVar* const idxp
                    = new AstVar{fl, VVarType::BLOCKTEMP, m_uniqueNames.get("__Vi"), keyp};
                idxp->usedLoopIdx(true);
                headerp->addElementsp(idxp);
                indexp = V3Randomize::normalizedArrayIndex(objectp,
                                                           new AstVarRef{fl, idxp, VAccess::READ});
            }
            const std::string fmt = VN_IS(dtp, UnpackArrayDType) ? "%x" : keyHexFormat(keyp);
            AstNodeExpr* const nameArgsp
                = AstNode::addNext<AstNodeExpr>(objectNamep, indexp->cloneTree(false));
            objectNamep = new AstSFormatF{fl, "%s." + fmt, false, nameArgsp};
            objectp = newSel(fl, objectp, indexp);
            dtp = dtp->subDTypep()->skipRefp();
        }
        AstIf* const ifNonNullp
            = new AstIf{fl, new AstNeq{fl, objectp, new AstConst{fl, AstConst::Null{}}}, nullptr};
        createWriteVarForClassFields(elemClassRefDtp->classp(), objectp, objectNamep, varp,
                                     memberRefp, ifNonNullp);
        VL_DO_DANGLING(objectNamep->deleteTree(), objectNamep);
        varp->user3(true);
        if (selected)
            initp->addStmtsp(ifNonNullp);
        else
            initp->addStmtsp(new AstForeach{fl, headerp, ifNonNullp});
    }

    void createSolverVarHandle(AstVar* const varp, const bool bindStructFields,
                               const bool isGlobalConstrained, const bool foreignStatic,
                               const RandomizeMode randMode, AstMemberRef* const memberRefp,
                               const std::string& smtName, AstNodeModule* const classOrPackagep,
                               AstNodeModule* const classp, AstBegin* initp) {
        initp = guardReceiverPath(initp, memberRefp);
        uint32_t unpackedDims = 0;
        if (varp->dtypeSkipRefp()->isNonPackedArray()) {
            unpackedDims = varp->dtypep()->dimensions(false).second;
        }
        if (VN_IS(varp->dtypeSkipRefp(), StructDType)
            && !VN_AS(varp->dtypeSkipRefp(), StructDType)->packed()) {
            markStructConstrainedRandRecurse(varp->dtypeSkipRefp());
            unpackedDims = 1;
        }
        AstCMethodHard* const methodp = new AstCMethodHard{
            varp->fileline(),
            new AstVarRef{varp->fileline(), VN_AS(m_genp->user2p(), NodeModule), m_genp,
                          VAccess::READWRITE},
            (memberRefp || bindStructFields) ? VCMethod::RANDOMIZER_WRITE_OBJECT_VAR
                                             : VCMethod::RANDOMIZER_WRITE_VAR};
        methodp->dtypeSetVoid();
        if (memberRefp) {
            methodp->addPinsp(memberRefp);
        } else {
            AstVarRef* const varRefp
                = new AstVarRef{varp->fileline(), classp, varp, VAccess::WRITE};
            varRefp->classOrPackagep(classOrPackagep);
            methodp->addPinsp(varRefp);
        }
        const size_t width = SmtUtil::arrayElementDTypep(varp->dtypep())->width();
        methodp->addPinsp(new AstConst{varp->fileline(), AstConst::Unsized64{}, width});
        AstNodeExpr* const varnamep = new AstCExpr{varp->fileline(), AstCExpr::Pure{},
                                                   "\"" + smtName + "\"", varp->width()};
        varnamep->dtypep(varp->dtypep());
        methodp->addPinsp(varnamep);
        methodp->addPinsp(
            new AstConst{varp->dtypep()->fileline(), AstConst::Unsized64{}, unpackedDims});
        // The rand_mode of a sub-object member or of a foreign static is not in this
        // generator's rand_mode arrays
        const bool foreignMode = memberRefp || foreignStatic;
        if (randMode.usesMode && !foreignMode) {
            methodp->addPinsp(
                new AstConst{varp->fileline(), AstConst::Unsized64{}, randMode.index});
        }
        // A foreignMode variable with rand_mode is always registered (keeps it in the
        // solver for constraint evaluation), with its disabled state toggled so the
        // solver skips write-back when rand_mode is off.
        initp->addStmtsp(methodp->makeStmt());
        if (varp->lifetime().isStatic() && randMode.usesMode) {
            AstCMethodHard* const markp = new AstCMethodHard{
                varp->fileline(),
                new AstVarRef{varp->fileline(), VN_AS(m_genp->user2p(), NodeModule), m_genp,
                              VAccess::READWRITE},
                VCMethod::RANDOMIZER_MARK_VAR_STATIC};
            AstNodeExpr* const namep = new AstCExpr{varp->fileline(), AstCExpr::Pure{},
                                                    "\"" + smtName + "\"", varp->width()};
            namep->dtypep(varp->dtypep());
            markp->addPinsp(namep);
            markp->dtypeSetVoid();
            initp->addStmtsp(markp->makeStmt());
        }
        if (foreignMode && randMode.usesMode) {
            setRandMode(varp, memberRefp, smtName, randMode, initp);
        }
        // If randc, also emit markRandc() for cyclic tracking
        if (varp->isRandC()) markRandc(varp, memberRefp, smtName, initp);
    }

    AstNodeExpr* createVarExprp(AstNodeVarRef* nodep, const RandomizeMode randMode,
                                const std::string& smtName, const bool isGlobalConstrained,
                                AstMemberRef* memberRefp, AstVar* const varp) {
        // Use AstSFormatF (not AstConst{String}) to prevent editFormat/V3Const
        // from reformatting the SMT variable name into a hex literal
        AstNodeExpr* exprp = new AstSFormatF{
            nodep->fileline(), m_nestedAccessp ? m_varNames.name(nodep) : smtName, false, nullptr};
        if (nodep->user4() && m_guardedSizeVars.count(varp)) {
            // Record a real size expression only when the enclosing constraint is active.
            // The nonnegative bound on a size proxy is a domain, not a reason to resize.
            FileLine* const fl = nodep->fileline();
            AstCExpr* const namep = new AstCExpr{fl};
            namep->dtypep(nodep->findStringDType());
            namep->add(new AstVarRef{fl, VN_AS(m_genp->user2p(), NodeModule), m_genp,
                                     VAccess::READWRITE});
            namep->add(".classSizeUse(\"" + smtName + "\", ");
            if (AstNodeExpr* const guardp = rowGuardTerm(fl))
                namep->add(guardp);
            else
                namep->add("\"#b1\"");
            namep->add(m_inSoft && !m_inSoftGuard ? ", true" : ", false");
            if (m_boundRank >= 0) namep->add(", " + cvtToStr(m_boundRank));
            namep->add(")");
            exprp->deleteTree();
            exprp = new AstSFormatF{fl, "%s", false, namep};
        }
        if (!randMode.usesMode) {
            // Global constraints keep nodep alive for write_var processing
            if (!isGlobalConstrained) VL_DO_DANGLING(pushDeletep(nodep), nodep);
            return exprp;
        }

        // Get const format, using memberRefp if available for correct width/value
        AstNodeExpr* constFormatp
            = memberRefp ? getConstFormat(memberRefp->cloneTree(false)) : getConstFormat(nodep);

        AstNodeExpr* const atp = newMemberModeRead(varp, memberRefp, randMode, true);
        exprp = new AstCond{varp->fileline(), atp, exprp, constFormatp};
        exprp->user1(true);  // Mark as formatted
        return exprp;
    }

    // Lower an integral element or one of its members. Build each arm with a concrete
    // subscript so its value is either current state or the solver name of that member.
    void emitIndexedElements(AstNodeExpr* nodep, AstNodeSel* selp) {
        FileLine* const fl = nodep->fileline();
        const int width = nodep->width();
        AstVar* const loopVarp
            = new AstVar{fl, VVarType::BLOCKTEMP, "__Vindex", nodep->findIntDType()};
        AstForeachHeader* const headerp
            = new AstForeachHeader{fl, selp->fromp()->cloneTreePure(false), loopVarp};
        AstNodeExpr* slotp = V3Randomize::normalizedArrayIndex(
            selp->fromp(), new AstVarRef{fl, loopVarp, VAccess::READ});
        AstNodeExpr* const indexp = newIndex32p(selp->bitp()->unlinkFrBack());
        selp->bitp(slotp->cloneTree(false));
        // A state array may contain an unpacked struct which itself has rand fields.
        // Declarations inside the record never make a state array into a random one.
        bool randomValue = selp->fromp()->user1();
        if (randomValue && !VN_IS(selp, ArraySel)) m_elemSetText = true;
        for (AstNodeExpr* pathp = nodep; pathp != selp;) {
            auto* const fieldp = VN_AS(pathp, StructSel);
            randomValue &= fieldp->memberp()->rand().isRandomizable();
            pathp = fieldp->fromp();
        }
        nodep->user1(randomValue);
        selp->user1(randomValue);
        if (indexp->width() > slotp->width()) slotp = new AstExtend{fl, slotp, indexp->width()};
        AstNodeExpr* const eqp = new AstEq{fl, indexp, slotp};
        eqp->user1(true);
        VNRelinker relink;
        nodep->unlinkFrBack(&relink);
        AstNodeExpr* const termp = new AstCond{
            fl, eqp, nodep, new AstConst{fl, AstConst::WidthedValue{}, nodep->width(), 0}};
        termp->user1(true);
        AstVar* const textVarp = newTextVarp(nodep);
        AstStmtExpr* const appendp
            = newTermAppendp(fl, textVarp, VN_AS(iterateSubtreeReturnEdits(termp), NodeExpr));
        relink.relink(
            newTextBuildp(fl, textVarp, "", new AstForeach{fl, headerp, appendp},
                          newTextApplyp(fl, textVarp, "bvor", "(_ bv0 " + cvtToStr(width) + ")")));
    }

    // Element of a dynamic array or queue, counted from the front
    void visitElementSel(AstNodeSel* nodep) {
        if (editFormat(nodep)) return;
        FileLine* const fl = nodep->fileline();

        addStringNamePart(nodep->bitp(), "%x");
        const bool indexIsRand = nodep->bitp()->exists([](const AstNodeVarRef* const vrefp) {
            return vrefp->varp()->rand().isRandomizable();
        });
        if (nodep->fromp()->user1()) {
            // Queue/dynamic element: pre-edit clone for the rand_mode hoist, non-rand index
            // only. A std::randomize() with-clause argument carries no rand qualifier of its
            // own but is still part of the solve.
            {
                const AstNode* const basep = nodep->baseFromp(true);
                if (basep->name() == "__Vthis"
                    && VN_AS(basep->backp(), MemberRef)->varp()->isRand()) {
                    nodep->fromp()->v3warn(E_UNSUPPORTED,
                                           "Unsupported: Complex expression captured from "
                                           "current scope with randomized variable");
                    return;
                }
            }
            AstNodeExpr* const origp = indexIsRand ? nullptr : nodep->cloneTree(false);
            const AstVarRef* const baseRefp
                = m_structSel ? VN_CAST(nodep->fromp()->baseFromp(true), VarRef) : nullptr;
            if (baseRefp && VN_IS(nodep->bitp(), Const)
                && VN_IS(baseRefp->varp()->dtypep()->skipRefp(), DynArrayDType)
                && m_prepareConstrainedArraysp) {
                AstNodeExpr* const indexp = nodep->bitp()->cloneTreePure(false);
                AstNodeExpr* const arrayp = nodep->fromp()->cloneTreePure(false);
                AstCMethodHard* const currentSizep
                    = new AstCMethodHard{fl, arrayp->cloneTreePure(false), VCMethod::DYN_SIZE};
                currentSizep->dtypeSetInt();
                AstNodeExpr* const inRangeRequiredp = new AstLogAnd{
                    fl,
                    new AstLteS{fl, new AstConst{fl, AstConst::WidthedValue{}, indexp->width(), 0},
                                indexp->cloneTreePure(false)},
                    new AstGteS{fl, indexp->cloneTreePure(false), currentSizep}};
                AstCMethodHard* const resizep = new AstCMethodHard{
                    fl, arrayp, VCMethod::DYN_RESIZE, new AstAdd{fl, indexp, new AstConst{fl, 1}}};
                resizep->dtypeSetVoid();
                AstIf* const growp = new AstIf{fl, inRangeRequiredp, resizep->makeStmt()};
                m_prepareConstrainedArraysp->addStmtsp(growp);
                if (m_nativeBlocksp) m_nativeBlocksp->push_back(growp);
            }
            AstCMethodHard* const sizep
                = m_structSel ? new AstCMethodHard{fl, nodep->fromp()->cloneTreePure(false),
                                                   VCMethod::DYN_SIZE}
                              : nullptr;
            AstNodeExpr* const originalBitp = nodep->bitp();
            iterateChildren(nodep);
            AstNodeExpr* const bitp = nodep->bitp()->unlinkFrBack();
            AstSFormatF* newp;
            if (m_structSel) {
                if (AstSFormatF* const sformatfp = VN_CAST(bitp, SFormatF)) {
                    sformatfp->name("%x");
                }
                AstNodeExpr* const argsp = AstNode::addNext(nodep->fromp()->unlinkFrBack(), bitp);
                sizep->dtypeSetInt();
                castDerivedMembers(sizep);
                AstLogAnd* const condp = new AstLogAnd{
                    fl,
                    new AstLteS{
                        fl, new AstConst{fl, AstConst::WidthedValue{}, originalBitp->width(), 0},
                        originalBitp->cloneTreePure(false)},
                    new AstLtS{fl, originalBitp->cloneTreePure(false), sizep}};
                m_conditionp = m_conditionp ? new AstLogAnd{fl, m_conditionp, condp} : condp;
                newp = new AstSFormatF{fl, "%s.%s", false, argsp};
            } else {
                newp = createSolverArrDerefp(fl, nodep->fromp()->unlinkFrBack(), bitp);
            }
            nodep->replaceWith(newp);
            VL_DO_DANGLING(pushDeletep(nodep), nodep);
            if (origp && !hoistRandModeOverSelectAndMember(newp, origp)) {
                VL_DO_DANGLING(origp->deleteTree(), origp);
            }

        } else if (isStateSelRandIndex(nodep)) {
            emitIndexedElements(nodep, nodep);
        } else if (indexIsRand) {
            nodep->v3warn(E_UNSUPPORTED,
                          "Unsupported: Randomization of an index to a non-random variable");

        } else {
            nodep->user1(false);
            UASSERT_OBJ(editFormat(nodep), nodep,
                        "editFormat should return true when user1 is false");
        }
    }

    // VISITORS
    void visit(AstNodeVarRef* nodep) override {
        const auto arg = m_argumentValues.find(nodep->varp());
        if (arg != m_argumentValues.end()) {
            FileLine* const fl = nodep->fileline();
            nodep->replaceWith(
                new AstSFormatF{fl, "%s", false, new AstVarRef{fl, arg->second, VAccess::READ}});
            VL_DO_DANGLING(pushDeletep(nodep), nodep);
            return;
        }
        if (m_inFunctionBody && editFormat(nodep)) return;
        AstVar* varp = nodep->varp();
        if (varp->user4p()) {
            bool isSizeRef = false;
            if (AstCMethodHard* const methodp = VN_CAST(nodep->backp(), CMethodHard)) {
                if (methodp->method() == VCMethod::ASSOC_SIZE
                    || methodp->method() == VCMethod::DYN_SIZE) {
                    isSizeRef = true;
                }
            }
            if (!isSizeRef && m_sizeConstrainedArraysp) { m_sizeConstrainedArraysp->insert(varp); }
        }

        // Check if this variable is marked as globally constrained
        const bool isGlobalConstrained = nodep->varp()->globalConstrained();

        AstMemberRef* memberRefp = nullptr;
        bool structSelOrCMeth = false;
        // Set below only when narrowing to one struct field/array element;
        // staying null means "check varp's own type" (see its use further down).
        AstNodeDType* selectedDtypep = nullptr;
        const std::string varName = m_varNames.name(varp);
        std::string smtName;
        if (m_nestedAccessp) {
            m_nestedAccessp->addVarNamePart(
                new AstSFormatF{varp->fileline(), varName, false, nullptr}, varName);
            smtName = m_nestedAccessp->smtName();
            memberRefp = m_nestedAccessp->accessTree();
        } else if (VN_IS(nodep->backp(), MemberRef)) {
            // Build complete path from topmost MemberRef
            AstNode* topMemberRefp = nodep->backp();
            while (VN_IS(topMemberRefp->backp(), MemberRef)) {
                topMemberRefp = topMemberRefp->backp();
            }
            memberRefp = VN_AS(topMemberRefp, MemberRef)->cloneTree(false);
            smtName = buildMemberPath(memberRefp);
        } else if (isSelOrMethod(nodep->backp())) {
            // Build complete path for topmost StructSel, element select or CMethodHard
            AstNode* topNodep = nodep->backp();
            while (isSelOrMethod(topNodep->backp())) topNodep = topNodep->backp();

            structSelOrCMeth = true;
            selectedDtypep = VN_AS(topNodep, NodeExpr)->dtypep();

            memberRefp = VN_CAST(topNodep, MemberRef);
            if (memberRefp) smtName = buildMemberPath(memberRefp);

            // Fall back to the root variable if the select did not supply a member path.
            if (smtName == "") smtName = varName;
        } else {
            // No MemberRef, StructSel, element select or CMethodHard: just variable name
            smtName = varName;
        }
        // Recorded so the runtime can tell constraints naming only randc variables apart
        // (#8058). A name matching no registered variable, as a nested access path formatted
        // at runtime does, must be taken as a non-randc variable, so its constraint is never
        // randc-only.
        UASSERT_OBJ(m_constraintVarsp, nodep,
                    "Variable reference outside a constraint expression");
        if (nodep->user1() && m_orderp && !m_nestedAccessp
            && (!m_indexedMemberNamepp
                || !VN_IS(SmtUtil::arrayElementDTypep(varp->dtypep()), ClassRefDType))) {
            m_orderp->names.emplace(m_callDepth, smtName);
        }
        if (nodep->user1()) {
            if (m_indexedMemberNamepp && m_nestedAccessp)
                *m_indexedMemberNamepp = m_nestedAccessp->cloneName();
            if (!m_inSoftGuard
                && (!m_inSoft || !m_indexedMemberNamepp
                    || (!m_nestedAccessp
                        && !VN_IS(SmtUtil::arrayElementDTypep(varp->dtypep()), ClassRefDType)))) {
                m_constraintVarsp->insert(smtName);
            }
        }

        if (memberRefp) varp = memberRefp->varp();
        // The SMT translation assumes bit-vector operands and does not
        // type-check; embedding a real value produces a malformed width.
        // Check the selected field/element's type, not the whole
        // struct/array's -- a real sibling field elsewhere is irrelevant.
        if (SmtUtil::dtypeContainsReal(structSelOrCMeth ? selectedDtypep : varp->dtypep())) {
            nodep->v3warn(E_UNSUPPORTED, "Unsupported: real value in this constraint expression");
            return;
        }
        AstNodeModule* const classOrPackagep = nodep->classOrPackagep();
        const RandomizeMode randMode = {.asUQuad = varp->user1()};
        const bool foreignStatic = !memberRefp && isForeignStatic(varp);
        // Unless reached through rand class handles, a foreign static is a state variable
        // even when its rand_mode is used
        if ((!randMode.usesMode || foreignStatic) && editFormat(nodep)) return;

        // A member reached through a class handle has the type and the name of the select
        const bool enumMember = memberRefp && !m_nestedAccessp;
        AstNodeDType* const enumRefDtp = enumMember ? memberRefp->dtypep() : nodep->dtypep();
        const std::string enumName = enumMember ? smtName : varName;
        AstEnumDType* const enumDtp = enumElementDTypep(enumRefDtp);
        if (enumDtp && !m_rangeConstrainedEnums.count(enumName)) {
            AstVar* genVarp = m_genp;
            if (m_classp && m_classp->user3p()) genVarp = VN_AS(m_classp->user3p(), Var);
            UASSERT_OBJ(genVarp, nodep, "No 'randomize' variable in m_genp or m_classp");
            AstCMethodHard* const enumRangeExprp = createEnumConstraint(
                nodep->fileline(), new AstConst{nodep->fileline(), AstConst::String{}, enumName},
                enumDtp, genVarp);
            AstBegin* targetp = m_inlineInitBlockp;
            if (!targetp && m_constrSetupTaskp && !memberRefp && VN_IS(varp->user2p(), Class)) {
                // The variable is registered in new(), so classes that do not apply this
                // constraint also solve it. The range is kept with the registration.
                if (varp->user3()) {
                    VL_DO_DANGLING(enumRangeExprp->deleteTree(), enumRangeExprp);
                } else {
                    AstNodeFTask* const newp = VN_AS(
                        m_memberMap.findMember(VN_AS(varp->user2p(), Class), "new"), NodeFTask);
                    UASSERT_OBJ(newp, varp, "No new() in class");
                    newInitBlockp(newp)->addStmtsp(enumRangeExprp->makeStmt());
                }
            } else {
                if (!targetp) {
                    // The constraint setup task is also called by derived classes
                    AstNodeFTask* const taskp
                        = m_constrSetupTaskp
                              ? m_constrSetupTaskp
                              : SmtUtil::getCreateConstraintSetupFunc(m_classp, m_memberMap);
                    targetp = newInitBlockp(taskp);
                }
                targetp->addStmtsp(enumRangeExprp->makeStmt());
            }
            m_rangeConstrainedEnums.insert(enumName);
        }

        VNRelinker relinker;
        nodep->unlinkFrBack(&relinker);
        AstNodeExpr* const exprp
            = createVarExprp(nodep, randMode, smtName, isGlobalConstrained, memberRefp, varp);
        relinker.relink(exprp);

        AstNodeDType* elemDtp = varp->dtypep()->skipRefp();
        while (elemDtp->isNonPackedArray()) elemDtp = elemDtp->subDTypep()->skipRefp();
        AstClassRefDType* const elemClassRefDtp = VN_CAST(elemDtp, ClassRefDType);
        const bool isClassRefArray
            = elemClassRefDtp && varp->dtypep()->skipRefp()->isNonPackedArray();

        // Whole struct arrays register individual field addresses. Bind them during
        // constraint setup, when the current keys and working storage are known.
        const bool bindStructFields
            = !structSelOrCMeth && varp->dtypep()->skipRefp()->isNonPackedArray()
              && VN_IS(elemDtp, NodeUOrStructDType) && elemDtp->isCompound();

        // A derived solve does not call the declaring class's randomize(). Bind
        // selected struct fields with their constraint, including through a base
        // handle. Arrays retain their own registration after the size solve.
        const bool selectedStruct
            = structSelOrCMeth && VN_IS(varp->dtypeSkipRefp(), StructDType) && !foreignStatic;
        const bool bindMember = memberRefp || bindStructFields || selectedStruct;

        // Register each name for the generator that owns it. user3 marks a solver-owned
        // field before lowering and cannot tell whether that generator has registered it.
        // Inline generators and setup tasks for a selected object have their own bindings.
        const bool perConstraint
            = m_inlineInitBlockp || (m_constrSetupTaskp && (bindMember || isClassRefArray));
        // A foreach-indexed registration runs only when its loop executes. Another loop
        // with the same index spelling can be in a different branch or have different bounds.
        const bool loopBinding
            = m_nestedAccessp && m_foreachBodyp && referencesForeachIdx(memberRefp);
        auto& writtenVars = perConstraint ? m_inlineWrittenVars : m_writtenVars;
        auto& bindings = loopBinding ? m_loopWrittenVars : writtenVars;
        if (bindings.insert(smtName).second) {
            // For global constraints, delete nodep after processing
            if (isGlobalConstrained && !nodep->backp()) VL_DO_DANGLING(pushDeletep(nodep), nodep);

            // A foreign static is registered in this class's randomize(), where its rand_mode,
            // held by its own class, is applied on each call
            AstNodeModule* const classp
                = foreignStatic ? m_classp : getLeftmostVarModulep(memberRefp, varp);
            // The solver stores element addresses. A queue inside a fixed array can
            // also move when a snapshot shares its storage or the user resizes a row.
            const AstNodeDType* storagep = varp->dtypep()->skipRefp();
            while (VN_IS(storagep, UnpackArrayDType)) storagep = storagep->subDTypep()->skipRefp();
            const bool dynamicStorage = storagep->isNonPackedArray();
            // Handle arrays must be walked at solve time, since their elements may be
            // allocated after construction. A direct array belongs to its declaring class.
            const bool walkArray = isClassRefArray && !m_nestedAccessp;
            AstBegin* const initp = getInitp(
                varp, bindMember || walkArray, structSelOrCMeth || foreignStatic || dynamicStorage,
                walkArray ? VN_AS(varp->user2p(), NodeModule) : classp);
            if (m_nestedAccessp) {
                // Bind a nested field only while its full receiver path exists. Keep the
                // guard and all of the field's metadata in the same foreach scope.
                FileLine* const fl = memberRefp->fileline();
                AstBegin* const registrationp = new AstBegin{fl, "", nullptr, true};
                AstBegin* const bodyp = guardReceiverPath(registrationp, memberRefp);
                if (AstEnumDType* const dtp = enumElementDTypep(memberRefp->dtypep())) {
                    AstCMethodHard* const domainp
                        = createEnumConstraint(fl, m_nestedAccessp->cloneName(), dtp, m_genp);
                    bodyp->addStmtsp(domainp->makeStmt());
                }
                AstStmtExpr* const writeVarStmtp = m_nestedAccessp->makeWriteVarStmt(varp, m_genp);
                bodyp->addStmtsp(writeVarStmtp);
                {
                    VL_RESTORER(m_foreachBodyp);
                    m_foreachBodyp = nullptr;  // Place the complete registration below.
                    if (AstNodeExpr* const enabledp = enabledMemberPath(memberRefp)) {
                        bodyp->addStmtsp(
                            newRandModeUpdate(fl, enabledp, m_nestedAccessp->cloneName()));
                    }
                    if (varp->isRandC()) markRandc(varp, memberRefp, smtName, bodyp);
                }
                addRegistrationStmt(registrationp, initp);
            } else if (isClassRefArray) {
                createSolverArrayHandle(varp, elemClassRefDtp, classOrPackagep, smtName,
                                        memberRefp, initp);
            } else {
                createSolverVarHandle(varp, bindStructFields, isGlobalConstrained, foreignStatic,
                                      randMode, memberRefp, smtName, classOrPackagep, classp,
                                      initp);
            }
        } else {
            // Variable already written, clean up cloned memberRefp if any
            if (memberRefp) VL_DO_DANGLING(memberRefp->deleteTree(), memberRefp);
            // Delete nodep if it's a global constraint (not deleted yet)
            if (isGlobalConstrained && !nodep->backp()) VL_DO_DANGLING(pushDeletep(nodep), nodep);
        }
        if (m_nestedAccessp) { VL_DO_DANGLING(delete m_nestedAccessp, m_nestedAccessp); }
    }
    // Build popcount expansion: (x & 1) + ((x & 2) >> 1) + ...
    // argp is consumed; caller must clone if reusing.
    AstNodeExpr* buildCountOnesExpansion(FileLine* fl, AstNodeExpr* argp) {
        const V3Number numOne{fl, argp->width(), 1};
        AstNodeExpr* sump = new AstAnd{fl, argp, new AstConst{fl, numOne}};
        sump->user1(true);
        for (int i = 1; i < argp->width(); i++) {
            V3Number numBitMask{fl, argp->width(), 0};
            numBitMask.setBit(i, 1);
            AstAnd* const andp
                = new AstAnd{fl, argp->cloneTreePure(false), new AstConst{fl, numBitMask}};
            andp->user1(true);
            AstShiftR* const shiftp
                = new AstShiftR{fl, andp,
                                new AstConst{fl, AstConst::WidthedValue{}, argp->width(),
                                             static_cast<uint32_t>(i)}};
            shiftp->user1(true);
            sump = new AstAdd{fl, sump, shiftp};
            sump->user1(true);
        }
        return sump;
    }

    void visit(AstCountOnes* nodep) override {
        FileLine* const fl = nodep->fileline();
        AstNodeExpr* const argp = nodep->lhsp()->unlinkFrBack();
        AstNodeExpr* sump = buildCountOnesExpansion(fl, argp);
        sump = adjustWidth(fl, sump, nodep->width(), nodep->dtypep()->numeric());
        sump->user1(true);
        nodep->replaceWith(sump);
        VL_DO_DANGLING(nodep->deleteTree(), nodep);
        iterate(sump);
    }
    void visit(AstRedXor* nodep) override {
        if (editFormat(nodep)) return;

        // Build popcount expansion: (extract x 1 1) ^ (extract x 2 2) ^ ...
        FileLine* const fl = nodep->fileline();
        AstNodeExpr* const argp = nodep->lhsp()->unlinkFrBack();

        AstNodeExpr* redxorp = new AstSel{fl, argp, 0, 1};
        redxorp->user1(true);
        for (int i = 1; i < argp->width(); i++) {
            AstSel* const selp = new AstSel{fl, argp->cloneTreePure(false), i, 1};
            selp->user1(true);

            redxorp = new AstXor{fl, redxorp, selp};
            redxorp->user1(true);
        }

        nodep->replaceWith(redxorp);
        VL_DO_DANGLING(nodep->deleteTree(), nodep);
        iterate(redxorp);
    }
    void visit(AstRedAnd* nodep) override {
        if (editFormat(nodep)) return;
        // Convert to (~x == 0)
        FileLine* const fl = nodep->fileline();
        AstNodeExpr* const argp = nodep->lhsp()->unlinkFrBack();
        const V3Number numZero{fl, argp->width(), 0};
        AstNodeExpr* const negp = new AstNot{fl, argp};
        negp->user1(true);
        AstNodeExpr* const eqp = new AstEq{fl, negp, new AstConst{fl, numZero}};
        eqp->user1(true);
        nodep->replaceWith(eqp);
        VL_DO_DANGLING(nodep->deleteTree(), nodep);
        iterate(eqp);
    }
    void visit(AstRedOr* nodep) override {
        if (editFormat(nodep)) return;
        // Convert to (x != 0)
        FileLine* const fl = nodep->fileline();
        AstNodeExpr* const argp = nodep->lhsp()->unlinkFrBack();
        const V3Number numZero{fl, argp->width(), 0};
        AstNodeExpr* const neqp = new AstNeq{fl, argp, new AstConst{fl, numZero}};
        neqp->user1(true);
        nodep->replaceWith(neqp);
        VL_DO_DANGLING(nodep->deleteTree(), nodep);
        iterate(neqp);
    }
    void visit(AstOneHot* nodep) override {
        if (editFormat(nodep)) return;
        // $onehot(x) = (x != 0) && ((x & (x-1)) == 0)
        FileLine* const fl = nodep->fileline();
        AstNodeExpr* const argp = nodep->lhsp()->unlinkFrBack();
        const int w = argp->width();

        const V3Number numZero{fl, w, 0};
        AstNeq* const neZerop
            = new AstNeq{fl, argp->cloneTreePure(false), new AstConst{fl, numZero}};
        neZerop->user1(true);

        const V3Number numOne{fl, w, 1};
        AstSub* const subp = new AstSub{fl, argp->cloneTreePure(false), new AstConst{fl, numOne}};
        subp->user1(true);

        AstAnd* const andp = new AstAnd{fl, argp, subp};
        andp->user1(true);

        const V3Number numZero2{fl, w, 0};
        AstEq* const eqZerop = new AstEq{fl, andp, new AstConst{fl, numZero2}};
        eqZerop->user1(true);

        AstLogAnd* const resultp = new AstLogAnd{fl, neZerop, eqZerop};
        resultp->user1(true);

        nodep->replaceWith(resultp);
        VL_DO_DANGLING(nodep->deleteTree(), nodep);
        iterate(resultp);
    }
    void visit(AstOneHot0* nodep) override {
        if (editFormat(nodep)) return;
        // $onehot0(x) = (x & (x-1)) == 0
        FileLine* const fl = nodep->fileline();
        AstNodeExpr* const argp = nodep->lhsp()->unlinkFrBack();
        const int w = argp->width();

        const V3Number numOne{fl, w, 1};
        AstSub* const subp = new AstSub{fl, argp->cloneTreePure(false), new AstConst{fl, numOne}};
        subp->dtypeFrom(argp);
        subp->user1(true);

        AstAnd* const andp = new AstAnd{fl, argp, subp};
        andp->dtypeFrom(argp);
        andp->user1(true);

        const V3Number numZero{fl, w, 0};
        AstEq* const eqp = new AstEq{fl, andp, new AstConst{fl, numZero}};
        eqp->user1(true);

        nodep->replaceWith(eqp);
        VL_DO_DANGLING(nodep->deleteTree(), nodep);
        iterate(eqp);
    }
    void visit(AstCountBits* nodep) override {
        if (editFormat(nodep)) return;
        FileLine* const fl = nodep->fileline();

        bool countOnes = false;
        bool countZeros = false;
        for (AstNodeExpr* ctrlp : {nodep->rhsp(), nodep->thsp(), nodep->fhsp()}) {
            const AstConst* const cp = VN_CAST(ctrlp, Const);
            if (!cp) {
                nodep->v3warn(E_UNSUPPORTED,
                              "Unsupported: non-constant control in $countbits inside constraint");
                AstConst* const zerop
                    = new AstConst{fl, AstConst::WidthedValue{}, nodep->width(), 0U};
                nodep->replaceWith(zerop);
                VL_DO_DANGLING(nodep->deleteTree(), nodep);
                return;
            }
            if (cp->num().bitIs1(0) && !countOnes)
                countOnes = true;
            else if (cp->num().bitIs0(0) && !countZeros)
                countZeros = true;
        }

        AstNodeExpr* const argp = nodep->lhsp()->unlinkFrBack();
        const int argWidth = argp->width();
        AstNodeExpr* sump = nullptr;
        if (countOnes && countZeros) {
            // ones + zeros = width for 2-state types
            sump = new AstConst{fl, AstConst::WidthedValue{}, nodep->width(), (uint32_t)argWidth};
            VL_DO_DANGLING(argp->deleteTree(), argp);
        } else if (countOnes) {
            sump = buildCountOnesExpansion(fl, argp);
        } else if (countZeros) {
            // width - countones(x)
            AstNodeExpr* const onesCountp = buildCountOnesExpansion(fl, argp);
            const V3Number widthVal{nodep, onesCountp->width(), (uint32_t)argWidth};
            sump = new AstSub{fl, new AstConst{fl, widthVal}, onesCountp};
            sump->user1(true);
        } else {
            sump = new AstConst{fl, AstConst::WidthedValue{}, nodep->width(), 0U};
            VL_DO_DANGLING(argp->deleteTree(), argp);
        }

        sump = adjustWidth(fl, sump, nodep->width(), nodep->dtypep()->numeric());
        sump->user1(true);

        nodep->replaceWith(sump);
        VL_DO_DANGLING(nodep->deleteTree(), nodep);
        iterate(sump);
    }
    void visit(AstCLog2* nodep) override {
        if (editFormat(nodep)) return;
        // $clog2(x): ITE chain (x<=1)?0 : (x<=2)?1 : ... : argWidth
        FileLine* const fl = nodep->fileline();
        AstNodeExpr* const argp = nodep->lhsp()->unlinkFrBack();
        const int argWidth = argp->width();
        const int resultWidth = nodep->width();

        AstNodeExpr* resultp
            = new AstConst{fl, AstConst::WidthedValue{}, resultWidth, (uint32_t)argWidth};

        for (int k = argWidth - 1; k >= 0; k--) {
            V3Number threshold{fl, argWidth, 0};
            if (k < 32)
                threshold.setLong(1ULL << k);
            else
                threshold.setBit(k, 1);

            AstLte* const ltep
                = new AstLte{fl, argp->cloneTreePure(false), new AstConst{fl, threshold}};
            ltep->user1(true);

            AstConst* const valuep
                = new AstConst{fl, AstConst::WidthedValue{}, resultWidth, (uint32_t)k};

            resultp = new AstCond{fl, ltep, valuep, resultp};
            resultp->dtypeChgSigned(VSigning::SIGNED);
            resultp->user1(true);
        }

        VL_DO_DANGLING(argp->deleteTree(), argp);
        nodep->replaceWith(resultp);
        VL_DO_DANGLING(nodep->deleteTree(), nodep);
        iterate(resultp);
    }
    void visit(AstIsUnbounded* nodep) override {
        // Only true for the literal '$' token, never a real expression, so
        // this always folds to false. It has no runtime implementation of
        // its own, so it must be substituted now rather than left for later.
        nodep->v3warn(CONSTRAINTIGN,
                      "Unsupported: $isunbounded() in a constraint, treating as constant");
        AstConst* const zerop = new AstConst{nodep->fileline(), AstConst::BitFalse{}};
        nodep->replaceWith(zerop);
        VL_DO_DANGLING(nodep->deleteTree(), nodep);
        // So the constant is rendered as an SMT literal like every other
        // folded constant here, instead of being left behind unconverted.
        iterate(zerop);
    }
    void handlePow(AstNodeBiop* nodep) {
        if (AstConst* const exponentp = VN_CAST(nodep->rhsp(), Const)) {
            FileLine* const fl = nodep->fileline();
            AstNodeExpr* const basep = nodep->lhsp();
            const V3Number numOne{nodep, basep->width(), 1};
            AstNodeExpr* powerp = new AstConst{fl, numOne};
            const bool baseSigned = VN_IS(nodep, PowSS) || VN_IS(nodep, PowSU);
            const int32_t exponent = baseSigned ? exponentp->toSInt() : exponentp->toUInt();
            if (exponent > 0) {
                for (int32_t i = 0; i < exponent; i++) {
                    if (baseSigned) {
                        powerp = new AstMulS{fl, powerp, basep->cloneTreePure(false)};
                    } else {
                        powerp = new AstMul{fl, powerp, basep->cloneTreePure(false)};
                    }
                    powerp->user1(true);
                }
            } else if (exponent < 0) {
                // Limit chain of divisions to max 2, because operations are on integers.
                // Two divisions are needed to preserve the sign.
                if (baseSigned) {
                    powerp = new AstDivS{fl, powerp, basep->cloneTreePure(false)};
                    powerp->user1(true);
                    powerp = new AstDivS{fl, powerp, basep->cloneTreePure(false)};
                    powerp->user1(true);
                } else {
                    powerp = new AstDiv{fl, powerp, basep->cloneTreePure(false)};
                    powerp->user1(true);
                }
            }
            nodep->replaceWith(powerp);
            VL_DO_DANGLING(nodep->deleteTree(), nodep);
            iterate(powerp);
        } else if (const AstConst* const basep = VN_CAST(nodep->lhsp(), Const)) {
            if (basep->num().toUInt() == 2) {
                // Non-constant exponent, base == 2: transform to shift-based SMT expression.
                // AstPow/AstPowSU (unsigned exponent): 2**n -> 1<<n
                // AstPowSS/AstPowUS (signed exponent): 2**n -> n>=0 ? 1<<n : 0
                // IEEE 1800-2023 ss11.4.3: integer base with negative exponent gives 0,
                // which ShiftL cannot represent; use SMT ite (AstCond -> bvsge + bvshl).
                FileLine* const fl = nodep->fileline();
                AstNodeExpr* const rhsp = nodep->rhsp()->unlinkFrBack();
                const int width = nodep->width();
                const bool rhsDependent = rhsp->user1();
                AstConst* const onep = new AstConst{fl, AstConst::WidthedValue{}, width, 1};
                AstShiftL* const shiftp = new AstShiftL{fl, onep, rhsp, width};
                shiftp->dtypeFrom(nodep);
                shiftp->user1(rhsDependent);
                AstNodeExpr* resultp = shiftp;
                if (VN_IS(nodep, PowSS) || VN_IS(nodep, PowUS)) {
                    // Signed exponent: guard 1<<n with n>=0 check
                    AstNodeExpr* const nClonep = rhsp->cloneTreePure(false);
                    nClonep->user1(rhsDependent);
                    AstConst* const zeroNp
                        = new AstConst{fl, AstConst::WidthedValue{}, rhsp->width(), 0};
                    AstGteS* const condp = new AstGteS{fl, nClonep, zeroNp};
                    condp->user1(rhsDependent);
                    AstConst* const zeroRp = new AstConst{fl, AstConst::WidthedValue{}, width, 0};
                    resultp = new AstCond{fl, condp, shiftp, zeroRp};
                    resultp->dtypeFrom(nodep);
                    resultp->user1(nodep->user1());
                }
                nodep->replaceWith(resultp);
                VL_DO_DANGLING(nodep->deleteTree(), nodep);
                iterate(resultp);
            } else {
                nodep->v3warn(CONSTRAINTIGN,
                              "Unsupported: Power (**) expression with non-2 base in constraint");
            }
        } else {
            nodep->v3warn(
                CONSTRAINTIGN,
                "Unsupported: Power (**) expression with non-constant exponent in constraint");
        }
    }
    void visit(AstPow* nodep) override { handlePow(nodep); }
    void visit(AstPowSS* nodep) override { handlePow(nodep); }
    void visit(AstPowSU* nodep) override { handlePow(nodep); }
    void visit(AstPowUS* nodep) override { handlePow(nodep); }
    // SMT-LIB2 shift operations (bvshl/bvlshr/bvashr) require both operands
    // to have the same bitvector width. Extend the narrower operand, then
    // truncate the result if the value was widened. Never truncate the shift
    // amount, as large shifts must still shift out all of the original bits.
    void handleShift(AstNodeBiop* nodep) {
        if (editFormat(nodep)) return;
        const int lhsWidth = nodep->lhsp()->width();
        const int rhsWidth = nodep->rhsp()->width();
        if (rhsWidth < lhsWidth) {
            FileLine* const fl = nodep->fileline();
            AstNodeExpr* const rhsp = nodep->rhsp()->unlinkFrBack();
            AstExtend* const extendp = new AstExtend{fl, rhsp, lhsWidth};
            // Always visit the wrapper: a rand MemberRef can have user1 unset until its
            // own visitor translates it. Copying that flag would format the entire
            // extension from the pre-randomize value. Non-rand children are still
            // formatted as constants by their own visitors.
            extendp->user1(true);
            nodep->rhsp(extendp);
        } else if (rhsWidth > lhsWidth) {
            FileLine* const fl = nodep->fileline();
            AstNodeDType* const dtypep = nodep->dtypep();
            AstNodeExpr* const lhsp = nodep->lhsp()->unlinkFrBack();
            AstNodeExpr* const extendp
                = VN_IS(nodep, ShiftRS)
                      ? static_cast<AstNodeExpr*>(new AstExtendS{fl, lhsp, rhsWidth})
                      : static_cast<AstNodeExpr*>(new AstExtend{fl, lhsp, rhsWidth});
            // Likewise, visit the extension instead of prematurely formatting rand
            // member selections as constants.
            extendp->user1(true);
            nodep->lhsp(extendp);
            nodep->dtypeSetLogicSized(rhsWidth, dtypep->numeric());
            VNRelinker relinker;
            nodep->unlinkFrBack(&relinker);
            AstSel* const selp = new AstSel{fl, nodep, 0, lhsWidth};
            selp->dtypep(dtypep);
            selp->user1(nodep->user1());
            relinker.relink(selp);
            iterate(selp);
            return;
        }
        editSMT(nodep, nodep->lhsp(), nodep->rhsp());
    }
    void visit(AstShiftL* nodep) override { handleShift(nodep); }
    void visit(AstShiftR* nodep) override { handleShift(nodep); }
    void visit(AstShiftRS* nodep) override { handleShift(nodep); }
    void visit(AstNodeBiop* nodep) override {
        if (editFormat(nodep)) return;
        const bool isAnd = VN_IS(nodep, LogAnd);
        if ((isAnd || VN_IS(nodep, LogOr))
            && nodep->rhsp()->exists([](const AstMemberRef* fieldp) {
                   return !fieldp->fromp()->user1()
                          && VN_IS(fieldp->fromp()->dtypep()->skipRefp(), ClassRefDType);
               })) {
            // A state term on the left can determine the result before the solver
            // formats a field access on the right.
            FileLine* const fl = nodep->fileline();
            AstNodeExpr* const lhsp = nodep->lhsp()->unlinkFrBack();
            AstNodeExpr* rhsp = nodep->rhsp()->unlinkFrBack();
            if (rhsp->width() != 1) {
                AstRedOr* const boolp = new AstRedOr{fl, rhsp};
                boolp->user1(rhsp->user1());
                rhsp = boolp;
            }
            AstConst* const shortCircuitp = new AstConst{fl, AstConst::BitTrue{}, !isAnd};
            AstCond* const condp = new AstCond{fl, lhsp, isAnd ? rhsp : shortCircuitp,
                                               isAnd ? shortCircuitp : rhsp};
            condp->dtypeFrom(nodep);
            condp->user1(true);
            nodep->replaceWith(condp);
            pushDeletep(nodep);
            iterate(condp);
            return;
        }
        editSMT(nodep, nodep->lhsp(), nodep->rhsp());
    }
    // The state factor belongs to the underlying conjunction/disjunction. A logical
    // negation exchanges which arm that factor can rule out.
    static AstNodeExpr* guardOperandp(AstNodeExpr* exprp, bool& inverted) {
        while (VN_IS(exprp, LogNot)
               || (VN_IS(exprp, Not) && exprp->width() == 1
                   && VN_AS(exprp, Not)->lhsp()->width() == 1)) {
            inverted = !inverted;
            exprp = VN_AS(exprp, NodeUniop)->lhsp();
        }
        return exprp;
    }

    // State factors can decide a logical condition before the solver sees any object field names.
    static void collectGuardTerms(AstNodeExpr* exprp, bool isAnd,
                                  std::vector<AstNodeExpr*>& stateTerms,
                                  std::vector<AstNodeExpr*>& solverTerms) {
        if (!exprp->user1()) {
            stateTerms.push_back(exprp);
        } else if (isAnd ? VN_IS(exprp, LogAnd) : VN_IS(exprp, LogOr)) {
            AstNodeBiop* const op = VN_AS(exprp, NodeBiop);
            collectGuardTerms(op->lhsp(), isAnd, stateTerms, solverTerms);
            collectGuardTerms(op->rhsp(), isAnd, stateTerms, solverTerms);
        } else {
            solverTerms.push_back(exprp);
        }
    }
    static AstNodeExpr* guardTermsp(const std::vector<AstNodeExpr*>& terms, bool isAnd,
                                    bool clone = false) {
        AstNodeExpr* resultp = nullptr;
        for (AstNodeExpr* termp : terms) {
            termp = clone ? termp->cloneTreePure(false) : termp->unlinkFrBack();
            if (resultp) {
                if (isAnd) {
                    resultp = new AstLogAnd{termp->fileline(), resultp, termp};
                } else {
                    resultp = new AstLogOr{termp->fileline(), resultp, termp};
                }
                resultp->user1(termp->user1());
            } else {
                resultp = termp;
            }
        }
        return resultp;
    }
    void visit(AstLogIf* nodep) override {
        bool inverted = false;
        AstNodeExpr* const guardp = guardOperandp(nodep->lhsp(), inverted);
        const bool negatedOr = inverted && VN_IS(guardp, LogOr);
        std::vector<AstNodeExpr*> stateTerms;
        std::vector<AstNodeExpr*> solverTerms;
        // !(state || rand) can be split just like !state && !rand.
        if (negatedOr || (!inverted && VN_IS(guardp, LogAnd))) {
            collectGuardTerms(guardp, !negatedOr, stateTerms, solverTerms);
        } else {
            collectGuardTerms(nodep->lhsp(), true, stateTerms, solverTerms);
        }
        if (stateTerms.empty()) {
            visit(static_cast<AstNodeBiop*>(nodep));
            return;
        }
        // An inactive branch may refer to a field of an object that does not exist.
        // Build only its active SMT term; keep the solver-dependent factors symbolic.
        FileLine* const fl = nodep->fileline();
        AstNodeExpr* statep = guardTermsp(stateTerms, !negatedOr);
        if (negatedOr) statep = new AstLogNot{fl, statep};
        AstNodeExpr* activep = nodep->rhsp()->unlinkFrBack();
        if (AstNodeExpr* solverp = guardTermsp(solverTerms, !negatedOr)) {
            if (negatedOr) {
                solverp = new AstLogNot{fl, solverp};
                solverp->user1(true);
            }
            activep = new AstLogIf{fl, solverp, activep};
            activep->user4(nodep->user4());
            activep->user1(true);
        }
        AstCond* const condp
            = new AstCond{fl, statep, activep, new AstConst{fl, AstConst::BitTrue{}}};
        condp->dtypeSetBit();
        condp->user1(nodep->user1());
        nodep->replaceWith(condp);
        VL_DO_DANGLING(pushDeletep(nodep), nodep);
        iterate(condp);
    }
    void visit(AstNodeUniop* nodep) override {
        if (editFormat(nodep)) return;
        editSMT(nodep, nodep->lhsp());
    }
    void visit(AstNodeTriop* nodep) override {
        if (editFormat(nodep)) return;
        editSMT(nodep, nodep->lhsp(), nodep->rhsp(), nodep->thsp());
    }
    void visit(AstCond* nodep) override {
        if (editFormat(nodep)) return;
        if (!nodep->condp()->user1()) {
            // Do not burden the solver if cond computable: (cond ? "then" : "else")
            const auto arm = [&](AstNodeExpr* armp, bool invert) {
                VL_RESTORER(m_rowGuardp);
                const RowGuard guard{m_rowGuardp, nodep->condp(), invert};
                m_rowGuardp = &guard;
                editOrderBranch(armp);
            };
            arm(nodep->thenp(), false);
            arm(nodep->elsep(), true);
            UASSERT_OBJ(
                nodep->thenp()->isString() && nodep->elsep()->isString(), nodep,
                "Branches of conditional expression in constraint not converted to strings");
            nodep->dtypeSetString();
            return;
        }
        bool inverted = false;
        AstNodeExpr* const guardp = guardOperandp(nodep->condp(), inverted);
        const bool isAnd = VN_IS(guardp, LogAnd);
        if (isAnd || VN_IS(guardp, LogOr)) {
            std::vector<AstNodeExpr*> stateTerms;
            std::vector<AstNodeExpr*> solverTerms;
            collectGuardTerms(guardp, isAnd, stateTerms, solverTerms);
            if (AstNodeExpr* const statep = guardTermsp(stateTerms, isAnd, true)) {
                // A false conjunction factor rules out the true arm; a true disjunction
                // factor rules out the false arm. The solver still chooses between both
                // arms whenever the state alone cannot determine the result.
                FileLine* const fl = nodep->fileline();
                AstNodeExpr* const armp = (isAnd != inverted) ? nodep->thenp() : nodep->elsep();
                VNRelinker handle;
                armp->unlinkFrBack(&handle);
                AstConst* const zerop
                    = new AstConst{fl, AstConst::WidthedValue{}, nodep->width(), 0};
                AstCond* const selectedp
                    = new AstCond{fl, statep, isAnd ? armp : zerop, isAnd ? zerop : armp};
                selectedp->dtypeFrom(nodep);
                selectedp->user1(true);
                handle.relink(selectedp);
            }
        }
        // Fall back to "(ite cond then else)"
        visit(static_cast<AstNodeTriop*>(nodep));
    }
    void visit(AstReplicate* nodep) override {
        // Biop, but RHS is harmful
        if (editFormat(nodep)) return;
        editSMT(nodep, nodep->srcp());
    }
    void visit(AstSel* nodep) override {
        if (editFormat(nodep)) return;
        VNRelinker handle;
        FileLine* const fl = nodep->fileline();
        if (!VN_IS(nodep->lsbp(), Const)) {
            // SMT extract needs constant bounds; shift by the variable index, select at zero
            AstNodeExpr* const fromp = nodep->fromp()->unlinkFrBack();
            AstNodeExpr* const lsbp = nodep->lsbp()->unlinkFrBack();
            AstShiftR* const shiftp = new AstShiftR{fl, fromp, lsbp, fromp->width()};
            shiftp->user1(true);
            nodep->fromp(shiftp);
            nodep->lsbp(new AstConst{fl, 0});
        }
        AstNodeExpr* const msbp = new AstSFormatF{
            fl, "%1d", false,
            new AstAdd{fl, nodep->lsbp()->cloneTreePure(false),
                       new AstConst{fl, static_cast<uint32_t>(nodep->widthConst() - 1)}}};
        AstNodeExpr* const lsbp
            = new AstSFormatF{fl, "%1d", false, nodep->lsbp()->unlinkFrBack(&handle)};
        handle.relink(lsbp);

        editSMT(nodep, nodep->fromp(), lsbp, msbp);
    }
    void visit(AstStructSel* nodep) override {
        if (editFormat(nodep)) return;
        if (!m_nestedAccessp && nodep->dtypep()->skipRefp()->isIntegralOrPacked()) {
            AstNodeExpr* basep = nodep->fromp();
            while (auto* const fieldp = VN_CAST(basep, StructSel)) basep = fieldp->fromp();
            if (VN_IS(basep, ArraySel) || VN_IS(basep, DynArraySel) || VN_IS(basep, QueueSel)) {
                auto* const selp = VN_AS(basep, NodeSel);
                if (selp->bitp()->user1() && V3Randomize::isRandomIndex(selp->bitp())) {
                    emitIndexedElements(nodep, selp);
                    return;
                }
            }
        }
        const bool outermost = !m_deferRandModeHoist;
        AstNodeExpr* const origp = outermost ? nodep->cloneTree(false) : nullptr;
        VL_RESTORER(m_structSel);
        m_structSel = true;
        AstNodeUOrStructDType* const structp = nodep->memberp()->parentp();
        if (VN_IS(structp, StructDType)) {
            AstNodeExpr* const fromp = nodep->fromp();
            // The directly-referenced member must reach the solver even when it carries no rand
            // qualifier (the constraint refers to it)
            nodep->memberp()->markConstrainedRand(true);
            if (isRandQualifiedPath(fromp)) {
                markStructConstrainedRandRecurse(fromp->dtypep());
            } else {
                structp->markConstrainedRand(true);
            }
        }
        if (outermost && editIntegralAssocSelect(nodep)) {
            VL_DO_DANGLING(pushDeletep(origp), origp);
            return;
        }
        // Mark Random for structArray
        if (VN_IS(nodep->fromp(), ArraySel) || VN_IS(nodep->fromp(), DynArraySel)
            || VN_IS(nodep->fromp(), QueueSel)) {
            AstNodeExpr* const fromp = VN_AS(nodep->fromp(), NodeSel)->fromp();
            if (isRandQualifiedPath(fromp)) {
                markStructConstrainedRandRecurse(fromp->dtypep()->skipRefp()->subDTypep());
            } else {
                structp->markConstrainedRand(true);
            }
        }
        {
            VL_RESTORER(m_deferRandModeHoist);
            m_deferRandModeHoist = true;
            iterateChildren(nodep);
        }
        FileLine* const fl = nodep->fileline();
        AstSFormatF* newp = nullptr;
        const AstSFormatF* const basep = VN_CAST(nodep->fromp(), SFormatF);
        if (basep && !basep->exprsp()) {
            newp = new AstSFormatF{fl, basep->name() + "." + nodep->name(), false, nullptr};
        } else {
            // Preserve a dynamic base, including a rand_mode gate, until the whole member
            // path can select between the solver name and the stored field value.
            if (basep && basep->name().rfind("%s.%s", 0) == 0) {
                AstNode* const keyp = basep->exprsp()->nextp();
                if (keyp && keyp->name().rfind("#x", 0) == 0) keyp->name("%x");
            }
            newp = new AstSFormatF{fl, "%s." + nodep->name(), false,
                                   nodep->fromp()->unlinkFrBack()};
        }
        nodep->replaceWith(newp);
        VL_DO_DANGLING(pushDeletep(nodep), nodep);
        AstCond* const modep = origp ? hoistRandModeOverSelectAndMember(newp, origp) : nullptr;
        if (origp && !modep) VL_DO_DANGLING(pushDeletep(origp), origp);
        if (outermost && m_orderp) {
            AstSFormatF* const activep = modep ? VN_AS(modep->thenp(), SFormatF) : newp;
            if (!activep->exprsp()) {
                m_orderp->names.emplace(m_callDepth, activep->name());
            } else {
                VNRelinker relink;
                activep->unlinkFrBack(&relink);
                relink.relink(orderReference(activep));
            }
        }
    }
    // Format of an array index or key in SMT names, normalized to standard bit widths
    static std::string keyHexFormat(const AstNodeDType* const keyDtp) {
        if (!keyDtp->isIntegralOrPacked()) return "%32x";  // String key
        const int width = keyDtp->width();
        if (width <= 8) return "%2x";
        if (width <= 16) return "%4x";
        return "%" + std::to_string(VL_WORDS_I(width) * 8) + "x";
    }
    void addStringNamePart(AstNodeExpr* const indexp, const std::string& fmt = "%32x") {
        if (m_nestedAccessp) {
            AstNodeExpr* const bitp = indexp->cloneTreePure(false);
            AstNodeExpr* const bitFormatp = new AstSFormatF{bitp->fileline(), fmt, false, bitp};
            AstSFormatF* const herep
                = new AstSFormatF{indexp->fileline(), "%s.%s", false, bitFormatp};
            m_nestedAccessp->addVarNamePart(herep, indexName(indexp));
        }
    }
    bool editIntegralAssocSelect(AstNodeExpr* nodep) {
        if (m_nestedAccessp || !nodep->dtypep()->skipRefp()->isIntegralOrPacked()) return false;
        AstNodeExpr* rootp = nodep;
        std::string field;
        while (AstStructSel* const fieldp = VN_CAST(rootp, StructSel)) {
            field = "." + fieldp->name() + field;
            rootp = fieldp->fromp();
        }
        if (m_structSel && field.empty()) return false;
        // A state associative array may contain fixed arrays. Apply native
        // indices to each row, including the default for absent keys.
        const bool fixedRow = VN_IS(rootp, ArraySel);
        while (AstArraySel* const selp = VN_CAST(rootp, ArraySel)) {
            if (V3Randomize::isRandomIndex(selp->bitp())) return false;
            rootp = selp->fromp();
        }
        AstNodeExpr* const indexedp = rootp;
        std::vector<AstAssocSel*> selects;
        while (AstAssocSel* const selp = VN_CAST(rootp, AssocSel)) {
            if (!selp->bitp()->dtypep()->skipRefp()->isIntegralOrPacked()) break;
            selects.push_back(selp);
            rootp = selp->fromp();
        }
        if (selects.empty() || (fixedRow && rootp->user1())) return false;

        FileLine* const fl = nodep->fileline();
        AstNodeExpr* const arrayp = rootp->cloneTreePure(false);
        castDerivedMembers(arrayp);
        AstNodeExpr* namep = new AstConst{fl, AstConst::String{}, ""};
        if (rootp->user1()) {
            AstNodeExpr* const termp
                = VN_AS(iterateSubtreeReturnEdits(rootp->unlinkFrBack()), NodeExpr);
            if (AstCond* const gatep = VN_CAST(termp, Cond)) {
                // A frozen array still has to be indexed by the value chosen for the key.
                AstNodeExpr* const oldp = gatep->elsep();
                oldp->replaceWith(namep);
                VL_DO_DANGLING(oldp->deleteTree(), oldp);
            } else {
                VL_DO_DANGLING(namep->deleteTree(), namep);
            }
            namep = termp;
        }
        AstCExpr* const callp = new AstCExpr{fl};
        callp->dtypep(nodep->findStringDType());
        callp->add("vlRandAssocSelect(");
        callp->add(arrayp);
        callp->add(", ");
        callp->add(namep);
        callp->add(", " + std::to_string(nodep->width()));
        callp->add(", ");
        callp->add(new AstConst{fl, AstConst::String{}, field});
        callp->add(fixedRow ? ", [&]" : ", []");
        callp->add("(const auto& __Ventry) -> const auto& { return ");
        if (field.empty() && !fixedRow) {
            callp->add("__Ventry");
        } else {
            AstNodeExpr* const entryp = new AstCExpr{fl, AstCExpr::Pure{}, "__Ventry"};
            entryp->dtypeFrom(indexedp);
            AstNodeExpr* const readp = nodep->cloneTree(false);
            AstNodeExpr* basep = readp;
            while (AstStructSel* const selp = VN_CAST(basep, StructSel)) basep = selp->fromp();
            while (AstArraySel* const selp = VN_CAST(basep, ArraySel)) basep = selp->fromp();
            basep->replaceWith(entryp);
            VL_DO_DANGLING(basep->deleteTree(), basep);
            callp->add(readp);
        }
        callp->add("; }, ");
        callp->add(new AstConst{fl, AstConst::String{}, fl->filename()});
        callp->add(".c_str(), " + std::to_string(fl->lineno()));
        if (m_orderp && !field.empty()) {
            runtimeOrder();
            callp->add(", VlRandAssocOrder{&");
            callp->add(new AstVarRef{fl, VN_AS(m_genp->user2p(), NodeModule), m_genp,
                                     VAccess::READWRITE});
            callp->add(", " + cvtToStr(m_callDepth) + "}");
        }
        for (auto it = selects.rbegin(); it != selects.rend(); ++it) {
            AstNodeExpr* const indexp = (*it)->bitp()->unlinkFrBack();
            if (V3Randomize::isRandomIndex(indexp)) {
                const int keyWidth = indexp->width();
                callp->add(", VlRandAssocIndex{");
                VL_RESTORER(m_structSel);
                m_structSel = false;
                callp->add(VN_AS(iterateSubtreeReturnEdits(indexp), NodeExpr));
                callp->add(", " + std::to_string(keyWidth) + "}");
            } else {
                castDerivedMembers(indexp);
                callp->add(", vlRandAssocKnownIndex(");
                callp->add(indexp);
                callp->add(")");
            }
        }
        callp->add(")");
        nodep->replaceWith(callp);
        VL_DO_DANGLING(pushDeletep(nodep), nodep);
        return true;
    }

    void visitAssocSelect(AstNodeSel* nodep) {
        if (editFormat(nodep) || editIntegralAssocSelect(nodep)) return;
        FileLine* const fl = nodep->fileline();
        // Keep a pre-edit clone for the rand_mode hoist below.
        AstNodeSel* const origp = nodep->cloneTree(false);
        AstNodeExpr* const bitp = nodep->bitp();
        const AstNodeDType* const keyDtp = bitp->dtypep()->skipRefp();
        const bool keyIsPackedString = VN_IS(bitp, CvtPackString);
        const bool keyIsString = !keyIsPackedString && keyDtp->isString();
        const bool keyIsIntegral = keyDtp->isIntegralOrPacked();
        const bool elemMemberRef = VN_IS(nodep->backp(), MemberRef);
        const AstNodeDType* const assocDtp = nodep->fromp()->dtypep()->skipRefp();
        if (VN_IS(assocDtp->subDTypep()->skipRefp(), ClassRefDType)
            && (keyIsString || keyIsPackedString || keyIsIntegral) && !elemMemberRef) {
            VNRelinker relinker;
            nodep->unlinkFrBack(&relinker);
            AstCExpr* const handlep = new AstCExpr{fl, ""};
            handlep->add(nodep);
            handlep->add(".operator->()");
            handlep->dtypep(nodep->findUInt64DType());
            relinker.relink(getConstFormat(new AstCCast{fl, handlep, 64}));
            VL_DO_DANGLING(origp->deleteTree(), origp);
            return;
        }
        AstSFormatF* newp = nullptr;
        if (keyIsString) {
            addStringNamePart(bitp);
            VNRelinker handle;
            AstNodeExpr* const idxp = new AstSFormatF{fl, (m_structSel ? "%32x" : "#x%32x"), false,
                                                      nodep->bitp()->unlinkFrBack(&handle)};
            handle.relink(idxp);
            newp = editSMT(nodep, nodep->fromp(), idxp);
        } else if (keyIsPackedString) {
            AstCvtPackString* const stringp = VN_AS(nodep->bitp(), CvtPackString);
            const size_t stringSize = stringp->lhsp()->width();
            if (stringSize > 128) {
                stringp->v3warn(
                    CONSTRAINTIGN,
                    "Unsupported: Constrained randomization of associative array keys of "
                        << stringSize << "bits, limit is 128 bits");
            }
            addStringNamePart(nodep->bitp());
            VNRelinker handle;
            AstNodeExpr* const idxp = new AstSFormatF{fl, (m_structSel ? "%32x" : "#x%32x"), false,
                                                      stringp->lhsp()->unlinkFrBack(&handle)};
            handle.relink(idxp);
            newp = editSMT(nodep, nodep->fromp(), idxp);
        } else {
            if (keyIsIntegral) {
                const std::string fmt = (m_structSel ? "" : "#x") + keyHexFormat(keyDtp);
                if (m_nestedAccessp) addStringNamePart(nodep->bitp(), fmt);
                VNRelinker handle;
                AstNodeExpr* const idxp
                    = new AstSFormatF{fl, fmt, false, nodep->bitp()->unlinkFrBack(&handle)};
                handle.relink(idxp);
                newp = editSMT(nodep, nodep->fromp(), idxp);
            } else {
                nodep->bitp()->v3error(
                    "Illegal non-integral expression or subexpression in random constraint."
                    " (IEEE 1800-2023 18.3)");
                if (m_nestedAccessp) m_nestedAccessp->error();
            }
        }
        if (newp && m_structSel && newp->name() == "(select %s %s)") { newp->name("%s.%s"); }
        if (newp && origp->dtypep()->skipRefp()->isIntegralOrPacked() && !m_structSel
            && !m_deferRandModeHoist && !V3Randomize::isRandomIndex(origp->bitp())) {
            // Only existing keys are randomized (IEEE 1800-2023 18.4). Read the
            // array's native default when a state index selects a missing entry.
            AstNodeSel* const readp = origp->cloneTreePure(false);
            castDerivedMembers(readp);
            AstCMethodHard* const existsp
                = new AstCMethodHard{fl, readp->fromp()->cloneTreePure(false),
                                     VCMethod::ASSOC_EXISTS, readp->bitp()->cloneTreePure(false)};
            existsp->dtypeSetBit();
            AstCExpr* const defaultp = new AstCExpr{fl};
            defaultp->dtypeFrom(readp);
            defaultp->add("vlRandAssocDefault(");
            defaultp->add(readp->fromp()->unlinkFrBack());
            defaultp->add(", ");
            defaultp->add(new AstConst{fl, AstConst::String{}, fl->filename()});
            defaultp->add(".c_str(), " + std::to_string(fl->lineno()) + ")");
            VL_DO_DANGLING(readp->deleteTree(), readp);
            VNRelinker relinker;
            newp->unlinkFrBack(&relinker);
            relinker.relink(new AstCond{fl, existsp, newp, getConstFormat(defaultp)});
        }
        if (!newp || !hoistRandModeOverSelectAndMember(newp, origp)) {
            VL_DO_DANGLING(origp->deleteTree(), origp);
        }
    }
    void visit(AstAssocSel* nodep) override { visitAssocSelect(nodep); }
    void visit(AstWildcardSel* nodep) override { visitAssocSelect(nodep); }
    void renameArrayExpr(AstSFormatF* const newp) const {
        if (m_structSel) {
            newp->name("%s.%s");
            newp->exprsp()->nextp()->name("%x");
        }
    }
    // Build a scalar state lookup. A state index can be evaluated directly in C++;
    // a random index selects between the native element values in the solver.
    static AstNodeExpr* newStateLookup(const std::vector<AstArraySel*>& dims, size_t dim,
                                       AstNodeExpr* basep) {
        if (dim == dims.size()) {
            // An associative key preceding the fixed dimensions may still need solving.
            if (dims.front()->fromp()->user1()) basep->user1(true);
            return basep;
        }
        AstArraySel* const selp = dims[dim];
        AstNodeExpr* const indexp = selp->bitp();
        FileLine* const fl = selp->fileline();
        if (!V3Randomize::isRandomIndex(indexp)) {
            AstArraySel* const nextp = new AstArraySel{fl, basep, indexp->cloneTreePure(false)};
            nextp->dtypeFrom(selp);
            return newStateLookup(dims, dim + 1, nextp);
        }
        const int count
            = VN_AS(selp->fromp()->dtypep()->skipRefp(), UnpackArrayDType)->elementsConst();
        AstNodeExpr* resultp = new AstConst{fl, AstConst::WidthedValue{}, dims.back()->width(), 0};
        for (int i = count - 1; i >= 0; --i) {
            AstArraySel* const elemp = new AstArraySel{fl, basep->cloneTreePure(false), i};
            AstNodeExpr* const eqp
                = new AstEq{fl, indexp->cloneTreePure(false),
                            new AstConst{fl, AstConst::WidthedValue{}, indexp->width(),
                                         static_cast<uint32_t>(i)}};
            eqp->user1(true);
            resultp = new AstCond{fl, eqp, newStateLookup(dims, dim + 1, elemp), resultp};
            resultp->user1(true);
        }
        VL_DO_DANGLING(basep->deleteTree(), basep);
        return resultp;
    }
    void visit(AstArraySel* nodep) override {
        if (editFormat(nodep) || editIntegralAssocSelect(nodep)) return;
        FileLine* const fl = nodep->fileline();
        VNRelinker handle;
        // Check if index actually references a rand variable (not just user1,
        // which can be over-marked in sum/with expansion contexts). A
        // std::randomize() with-clause argument carries no rand qualifier of
        // its own but is still part of the solve.
        const bool indexIsRand = V3Randomize::isRandomIndex(nodep->bitp());
        if (m_nestedAccessp) {
            AstNodeExpr* const bitp = nodep->bitp()->cloneTreePure(false);
            AstNodeExpr* const bitFormatp
                = indexIsRand
                      ? new AstSFormatF{bitp->fileline(), m_varNames.name(bitp), false, nullptr}
                      : new AstSFormatF{bitp->fileline(), "%x", false, bitp};
            AstSFormatF* const herep
                = new AstSFormatF{nodep->fileline(), "%s.%s", false, bitFormatp};
            m_nestedAccessp->addVarNamePart(herep, indexName(bitp));
            if (indexIsRand) {
                nodep->v3warn(E_UNSUPPORTED,
                              "Unsupported: Randomized index in complex expression");
                m_nestedAccessp->error();
                VL_DO_DANGLING(bitp->deleteTree(), bitp);
                return;
            }
        }
        const AstNodeExpr* basep = fixedArrayBasep(nodep);
        while (const AstAssocSel* const selp = VN_CAST(basep, AssocSel)) {
            if (!selp->bitp()->dtypep()->skipRefp()->isIntegralOrPacked()) break;
            basep = selp->fromp();
        }
        if (!m_nestedAccessp && !basep->user1()
            && nodep->dtypep()->skipRefp()->isIntegralOrPacked()) {
            std::vector<AstArraySel*> dims;
            for (AstArraySel* selp = nodep; selp; selp = VN_CAST(selp->fromp(), ArraySel)) {
                dims.push_back(selp);
            }
            std::reverse(dims.begin(), dims.end());
            if (std::any_of(dims.begin(), dims.end(), [](AstArraySel* selp) {
                    return V3Randomize::isRandomIndex(selp->bitp());
                })) {
                AstNodeExpr* const resultp
                    = newStateLookup(dims, 0, dims.front()->fromp()->cloneTreePure(false));
                nodep->replaceWith(resultp);
                VL_DO_DANGLING(pushDeletep(nodep), nodep);
                iterate(resultp);
                return;
            }
        }
        if (indexIsRand) {
            // Index depends on rand variable -- keep as SMT symbol.
            // The bounds check uses the original width. SMT array indices are 32 bits.
            AstNodeExpr* indexp = nodep->bitp()->unlinkFrBack(&handle);
            if (indexp->width() != 32) {
                indexp = adjustWidth(fl, indexp, 32, VSigning::UNSIGNED);
                indexp->user1(true);
            }
            handle.relink(indexp);
            AstSFormatF* const newp = editSMT(nodep, nodep->fromp(), indexp);
            renameArrayExpr(newp);
        } else {
            // Index is constant or non-rand -- format as hex literal.
            // Keep a pre-edit clone for the rand_mode hoist below.
            AstNodeExpr* const origp = nodep->cloneTree(false);
            AstNodeExpr* const indexp
                = new AstSFormatF{fl, "#x%8x", false, nodep->bitp()->unlinkFrBack(&handle)};
            handle.relink(indexp);
            AstSFormatF* const newp = editSMT(nodep, nodep->fromp(), indexp);
            renameArrayExpr(newp);
            if (!newp || !hoistRandModeOverSelectAndMember(newp, origp)) {
                VL_DO_DANGLING(origp->deleteTree(), origp);
            }
        }
    }
    // True iff exprp is an element of a class's instance or static rand-mode array.
    bool isRandModeGate(const AstNodeExpr* exprp) const {
        const AstDynArraySel* const atp = VN_CAST(exprp, DynArraySel);
        if (!atp) return false;
        const AstVar* varp = nullptr;
        if (const AstVarRef* const refp = VN_CAST(atp->fromp(), VarRef)) {
            varp = refp->varp();
        } else if (const AstMemberRef* const memberRefp = VN_CAST(atp->fromp(), MemberRef)) {
            varp = memberRefp->varp();
        }
        if (!varp) return false;
        AstClass* const classp = VN_CAST(varp->user2p(), Class);
        return classp && (classp->user2p() == varp || findStaticRandModeVarMember(classp) == varp);
    }
    // Lift a rand_mode Cond above the (select ...) chain of a frozen array element.
    AstCond* hoistRandModeOverSelectAndMember(AstSFormatF* newp, AstNodeExpr* origp) {
        if (m_deferRandModeHoist) return nullptr;
        // Only for selects yielding a non-array element (full chains)
        if (VN_IS(origp->dtypep()->skipRefp(), UnpackArrayDType)) return nullptr;
        // Walk nested "(select %s %s)" frames down to a mode-gating AstCond
        std::vector<AstSFormatF*> frames;
        AstCond* modeCondp = nullptr;
        for (AstSFormatF* curp = newp;
             curp
             && (curp->name() == "(select %s %s)" || curp->name() == "%s.%s"
                 || curp->name().rfind("%s.", 0) == 0);) {
            AstNodeExpr* const firstp = curp->exprsp();
            frames.push_back(curp);
            if (AstCond* const condp = VN_CAST(firstp, Cond)) {
                if (isRandModeGate(condp->condp())) modeCondp = condp;
                break;
            }
            curp = VN_CAST(firstp, SFormatF);
        }
        if (!modeCondp) return nullptr;
        FileLine* const fl = newp->fileline();
        AstNodeExpr* const modep = modeCondp->condp()->unlinkFrBack();
        AstNodeExpr* activep = modeCondp->thenp()->unlinkFrBack();
        // Rebuild the select chain text around the SMT name, innermost first
        for (auto it = frames.rbegin(); it != frames.rend(); ++it) {
            AstNodeExpr* const remainingArgsp = VN_CAST((*it)->exprsp()->nextp(), NodeExpr);
            if (remainingArgsp) { remainingArgsp->unlinkFrBackWithNext(); }
            activep = new AstSFormatF{fl, (*it)->name(), false,
                                      AstNode::addNext(activep, remainingArgsp)};
        }
        AstCond* const hoistp = new AstCond{fl, modep, activep, getConstFormat(origp)};
        hoistp->user1(true);  // Mark as formatted
        newp->replaceWith(hoistp);
        VL_DO_DANGLING(pushDeletep(newp), newp);
        return hoistp;
    }
    // Access a field declared only by a derived class after its dynamic constraint was selected.
    bool castDerivedReceiver(AstMemberRef* memberp) {
        AstClass* const declarerp = VN_CAST(memberp->varp()->user2p(), Class);
        AstNodeExpr* const narrowedp
            = V3Randomize::narrowReceiver(m_memberMap, memberp->fromp(), declarerp);
        if (!narrowedp) return false;
        memberp->fromp(narrowedp);
        return true;
    }
    // A single property may have several unpacked dimensions. Its registration
    // loop visits every current handle; a path crossing into another object is distinct.
    static bool selectsRootHandleArray(const AstNodeExpr* fromp) {
        while (const AstNodeSel* const selp = VN_CAST(fromp, NodeSel)) fromp = selp->fromp();
        return VN_IS(fromp, VarRef);
    }
    void castDerivedMembers(AstNode* exprp) {
        exprp->foreach([&](AstMemberRef* fieldp) { castDerivedReceiver(fieldp); });
    }
    // Return the same solver name to the SMT formatter and to disable-soft bookkeeping.
    // The subscript is evaluated in its original loop, once for this constraint expression.
    AstNodeExpr* softReference(FileLine* fl, AstNodeExpr* namep) {
        AstCExpr* const refp = new AstCExpr{fl};
        refp->dtypeSetString();
        refp->add(
            new AstVarRef{fl, VN_AS(m_genp->user2p(), NodeModule), m_genp, VAccess::READWRITE});
        refp->add(".softReference(");
        refp->add(namep);
        refp->add(")");
        return refp;
    }
    AstNodeExpr* orderReference(AstNodeExpr* namep) {
        FileLine* const fl = namep->fileline();
        if (m_orderp) {
            runtimeOrder();
            AstCExpr* const callp = new AstCExpr{fl};
            callp->dtypeSetString();
            callp->add(new AstVarRef{fl, VN_AS(m_genp->user2p(), NodeModule), m_genp,
                                     VAccess::READWRITE});
            callp->add(".orderReference(");
            callp->add(namep);
            callp->add(", " + cvtToStr(m_callDepth) + ")");
            namep = callp;
        }
        // Both soft and order dependencies can return a computed solver name. If a
        // surrounding select revisits it, keep that text out of SV bit-vector formatting.
        if (VN_IS(namep, CExpr)) return new AstSFormatF{fl, "%s", false, namep};
        return namep;
    }
    void editArrayHandleMember(AstMemberRef* nodep) {
        AstNodeExpr* registeredNamep = nullptr;
        const bool soft = m_inSoft && !m_inSoftGuard;
        const bool record = (soft || m_orderp) && !m_indexedMemberNamepp;
        VL_RESTORER(m_indexedMemberNamepp);
        if (record) m_indexedMemberNamepp = &registeredNamep;
        AstMemberRef* const origp = nodep->cloneTree(false);
        {
            // A frozen handle array supplies the selected field's value, not the handle.
            VL_RESTORER(m_deferRandModeHoist);
            m_deferRandModeHoist = true;
            iterateChildren(nodep);
        }
        AstSFormatF* const newp
            = new AstSFormatF{nodep->fileline(), "%s." + m_varNames.name(nodep), false,
                              nodep->fromp()->unlinkFrBack()};
        const bool derived = castDerivedReceiver(origp);
        castDerivedMembers(origp->fromp());
        unsigned selections = 0;
        if (m_objectElementBodyp && !selectsRootHandleArray(origp->fromp())) {
            origp->fromp()->foreach([&](AstNodeSel* selp) {
                if (VN_IS(selp, ArraySel) || SmtUtil::isFrontElementSel(selp)) ++selections;
            });
        }
        AstNodeDType* const leafp = SmtUtil::arrayElementDTypep(nodep->dtypep());
        FileLine* const fl = nodep->fileline();
        nodep->replaceWith(newp);
        AstCond* const modep = hoistRandModeOverSelectAndMember(newp, origp);
        // A disabled field contributes its value to the predicate, but registration
        // and domain constraints always use the selected field's solver name.
        AstNodeExpr* const activep = modep ? modep->thenp() : static_cast<AstNodeExpr*>(newp);
        if (m_objectElementBodyp && (selections > 1 || derived)
            && nodep->varp()->rand().isRandomizable() && leafp->isIntegralOrPacked()) {
            // A path through more than one array cannot register the innermost receiver
            // from a class-wide loop. Bind the leaf where the complete index path is in scope.
            AstCMethodHard* const writep = new AstCMethodHard{
                nodep->fileline(),
                new AstVarRef{nodep->fileline(), VN_CAST(m_genp->user2p(), NodeModule), m_genp,
                              VAccess::READWRITE},
                VCMethod::RANDOMIZER_WRITE_OBJECT_VAR, origp->cloneTree(false)};
            writep->dtypeSetVoid();
            writep->addPinsp(new AstConst{nodep->fileline(), AstConst::Unsized64{},
                                          static_cast<uint64_t>(leafp->width())});
            writep->addPinsp(activep->cloneTree(false));
            writep->addPinsp(
                new AstConst{nodep->fileline(), nodep->dtypep()->dimensions(false).second});
            AstBegin* const registrationp = new AstBegin{nodep->fileline(), "", nullptr, true};
            m_objectElementBodyp->addDeclsp(registrationp);
            AstBegin* const bodyp = guardReceiverPath(registrationp, origp);
            bodyp->addStmtsp(writep->makeStmt());
            if (nodep->varp()->isRandC()) {
                bodyp->addStmtsp(newMarkRandc(nodep->varp(), origp, activep->cloneTree(false)));
            }
            if (AstEnumDType* const dtp = enumElementDTypep(origp->dtypep())) {
                bodyp->addStmtsp(
                    createEnumConstraint(origp->fileline(), activep->cloneTree(false), dtp, m_genp)
                        ->makeStmt());
            }
            if (AstNodeStmt* const pinp = newFrozenFieldPin(origp, activep)) {
                bodyp->addStmtsp(pinp);
            }
        }
        if (!modep) VL_DO_DANGLING(origp->deleteTree(), origp);
        if (record) {
            VNRelinker relink;
            activep->unlinkFrBack(&relink);
            AstNodeExpr* const namep = registeredNamep ? registeredNamep : activep;
            if (registeredNamep) VL_DO_DANGLING(pushDeletep(activep), activep);
            // A frozen field is still referenced syntactically; record its name without
            // evaluating the non-selected arm or registering its value as a solver name.
            if (soft && modep) {
                AstNodeExpr* const frozenp = modep->elsep()->unlinkFrBack();
                AstNodeStmt* const rememberp
                    = softReference(fl, namep->cloneTreePure(false))->makeStmt();
                modep->elsep(new AstExprStmt{fl, rememberp, frozenp});
            }
            relink.relink(orderReference(soft ? softReference(fl, namep) : namep));
        }
        VL_DO_DANGLING(pushDeletep(nodep), nodep);
    }
    void visit(AstMemberRef* nodep) override {
        if (m_inFunctionBody && editFormat(nodep)) return;
        // Check if rootVar is globalConstrained
        if (nodep->varp()->rand().isRandomizable() && nodep->fromp()) {
            FileLine* const fl = nodep->fileline();
            const std::string name = m_varNames.name(nodep);
            if (m_nestedAccessp) {
                AstSFormatF* const formatp = new AstSFormatF{fl, name, false, nullptr};
                m_nestedAccessp->addVarNamePart(new AstSFormatF{fl, "%s.%s", false, formatp},
                                                name);
            }
            AstNode* rootNodep = nodep->fromp();
            while (const AstMemberRef* const memberRefp = VN_CAST(rootNodep, MemberRef)) {
                rootNodep = memberRefp->fromp();
            }

            AstNodeSel* const arraySelp = VN_CAST(rootNodep, NodeSel);
            if (arraySelp
                && (VN_IS(arraySelp, ArraySel) || VN_IS(arraySelp, AssocSel)
                    || SmtUtil::isFrontElementSel(arraySelp))) {
                AstNodeDType* const arrayDtp = arraySelp->fromp()->dtypep()->skipRefp();
                AstNodeDType* const elemDtp
                    = arrayDtp->subDTypep() ? arrayDtp->subDTypep()->skipRefp() : nullptr;
                if (elemDtp && VN_IS(elemDtp, ClassRefDType) && nodep->user1()) {
                    const bool isSimple
                        = nodep->fromp() == rootNodep && selectsRootHandleArray(arraySelp);
                    if (!isSimple && !m_nestedAccessp) {
                        m_nestedAccessp = new NestedAccessPath(nodep->cloneTree(false));
                        AstSFormatF* const formatp = new AstSFormatF{fl, name, false, nullptr};
                        m_nestedAccessp->addVarNamePart(
                            new AstSFormatF{fl, "%s.%s", false, formatp}, name);
                    }
                    VL_RESTORER(m_structSel);
                    m_structSel = true;
                    nodep->user1(true);
                    arraySelp->user1(true);
                    editArrayHandleMember(nodep);
                    VL_DO_DANGLING(delete m_nestedAccessp, m_nestedAccessp);
                    return;
                }
            }
            // Check if the root variable participates in global constraints
            if (const AstVarRef* const varRefp = VN_CAST(rootNodep, VarRef)) {
                AstVar* const constrainedVarp = varRefp->varp();
                if (constrainedVarp->globalConstrained()) {
                    bool const beforeIterate = m_nestedAccessp;
                    // Global constraint - unwrap the MemberRef
                    iterateChildren(nodep);
                    if (beforeIterate) {
                        nodep->replaceWith(new AstSFormatF{fl, "%s." + name, false,
                                                           nodep->fromp()->unlinkFrBack()});
                    } else {
                        nodep->replaceWith(nodep->fromp()->unlinkFrBack());
                    }
                    VL_DO_DANGLING(nodep->deleteTree(), nodep);
                    return;
                }
            }
        }
        // Handle MemberRef references created by captureRefByThis()
        if (VN_IS(nodep->fromp(), VarRef)
            && nodep->fromp()->user1()  // Depending on a randomized variable
            && nodep->user2p()  // Pointer to containing module
            && VN_AS(nodep->user2p(), NodeModule) == nodep->varp()->user2p()) {
            // Convert to VarRef
            AstVarRef* const varRefp
                = new AstVarRef{nodep->fileline(), nodep->varp(), VAccess::READ};
            varRefp->user1(nodep->varp()->rand().isRandomizable());
            varRefp->classOrPackagep(VN_AS(nodep->user2p(), NodeModule));
            nodep->replaceWith(varRefp);
            VL_DO_DANGLING(pushDeletep(nodep), nodep);
            visit(varRefp);
        } else if (nodep->user1() && SmtUtil::isFrontElementSel(nodep->fromp())) {
            // Class ref array element member access (e.g., items[i].val)
            const AstNodeSel* const selp = VN_AS(nodep->fromp(), NodeSel);
            AstNodeDType* const arrayDtp = selp->fromp()->dtypep()->skipRefp();
            AstNodeDType* const elemDtp = arrayDtp->subDTypep()->skipRefp();
            if (VN_IS(elemDtp, ClassRefDType)) {
                VL_RESTORER(m_structSel);
                m_structSel = true;
                editArrayHandleMember(nodep);
                return;
            }
            // Not a class ref element, fall through to normal handling
            iterateChildren(nodep);
            nodep->replaceWith(nodep->fromp()->unlinkFrBack());
            VL_DO_DANGLING(nodep->deleteTree(), nodep);
            return;
        } else if (nodep->user1()) {
            iterateChildren(nodep);
            nodep->replaceWith(nodep->fromp()->unlinkFrBack());
            VL_DO_DANGLING(nodep->deleteTree(), nodep);
            return;
        } else {
            editFormat(nodep);
        }
    }
    void visit(AstSFormatF* nodep) override {}
    // One-bit copy of a constraint if condition, inverted for the else branch
    static AstNodeExpr* newGuardp(AstNodeExpr* condp, bool invert) {
        FileLine* const fl = condp->fileline();
        AstNodeExpr* guardp = condp->cloneTreePure(false);
        if (guardp->width() != 1) {
            guardp = new AstNeq{fl, guardp, new AstConst{fl, V3Number{fl, condp->width(), 0}}};
            guardp->dtypeSetBit();
            guardp->user1(condp->user1());
        }
        if (invert) {
            guardp = new AstLogNot{fl, guardp};
            guardp->dtypeSetBit();
            guardp->user1(condp->user1());
        }
        return guardp;
    }
    // Hoist soft constraints and disable directives in source order. The guard becomes
    // an SMT implication for a soft expression or a procedural condition for a directive.
    static void hoistSoft(AstNode* itemsp, AstNodeExpr* guardp, AstNode*& hoistedp) {
        for (AstNode *itemp = itemsp, *nextp; itemp; itemp = nextp) {
            nextp = itemp->nextp();
            FileLine* const fl = itemp->fileline();
            if (AstConstraintIf* const ifp = VN_CAST(itemp, ConstraintIf)) {
                // Handle existence selects native storage. Keep that test around the
                // hoisted rules so a missing handle never becomes a solver variable.
                if (SmtUtil::nativeReceiverGuard(ifp)) {
                    AstNode* thenp = nullptr;
                    AstNode* elsep = nullptr;
                    hoistSoft(ifp->thensp(), guardp, thenp);
                    hoistSoft(ifp->elsesp(), guardp, elsep);
                    if (thenp || elsep) {
                        AstConstraintIf* const nativep
                            = new AstConstraintIf{fl, ifp->condp()->cloneTreePure(false),
                                                  VN_CAST(thenp, NodeConstraintItem),
                                                  VN_CAST(elsep, NodeConstraintItem)};
                        nativep->user4(ifp->user4());
                        hoistedp = AstNode::addNextNull(hoistedp, nativep);
                    }
                    continue;
                }
                AstNodeExpr* const thenGuardp = new AstLogAnd{fl, guardp->cloneTreePure(false),
                                                              newGuardp(ifp->condp(), false)};
                AstNodeExpr* const elseGuardp = new AstLogAnd{fl, guardp->cloneTreePure(false),
                                                              newGuardp(ifp->condp(), true)};
                for (AstNodeExpr* const exprp : {thenGuardp, elseGuardp}) {
                    exprp->dtypeSetBit();
                    exprp->user1(true);
                }
                hoistSoft(ifp->thensp(), thenGuardp, hoistedp);
                hoistSoft(ifp->elsesp(), elseGuardp, hoistedp);
                VL_DO_DANGLING(thenGuardp->deleteTree(), thenGuardp);
                VL_DO_DANGLING(elseGuardp->deleteTree(), elseGuardp);
                continue;
            }
            if (AstConstraintForeach* const foreachp = VN_CAST(itemp, ConstraintForeach)) {
                AstNode* softp = nullptr;
                hoistSoft(foreachp->bodyp(), guardp, softp);
                if (!softp) continue;
                // Clone the header together with its soft items so their index references
                // relink to the new loop. Keep the hard items on their original header.
                AstNodeConstraintItem* const hardp = foreachp->bodyp();
                if (hardp) hardp->unlinkFrBackWithNext();
                foreachp->addBodyp(VN_AS(softp, NodeConstraintItem));
                AstConstraintForeach* const clonep = foreachp->cloneTree(false);
                foreachp->bodyp()->unlinkFrBackWithNext()->deleteTree();
                if (hardp) foreachp->addBodyp(hardp);
                if (foreachp->precondsp()) {
                    // The hoisted copy runs the per-element bucket draws.
                    foreachp->precondsp()->unlinkFrBackWithNext()->deleteTree();
                }
                hoistedp = AstNode::addNextNull(hoistedp, clonep);
                continue;
            }
            AstConstraintExpr* const cexprp = VN_CAST(itemp, ConstraintExpr);
            if (!cexprp || !(cexprp->isSoft() || cexprp->isDisableSoft())) continue;
            AstNodeExpr* const logIfp
                = new AstLogIf{fl, guardp->cloneTreePure(false), cexprp->exprp()->unlinkFrBack()};
            logIfp->dtypeSetBit();
            logIfp->user1(true);
            logIfp->user4(true);
            cexprp->exprp(logIfp);
            for (AstDistItem* const itemp : cexprp->retryspList()) {
                AstLogIf* const retryGuardp = new AstLogIf{fl, guardp->cloneTreePure(false),
                                                           itemp->rangep()->unlinkFrBack()};
                retryGuardp->dtypeSetBit();
                retryGuardp->user1(true);
                retryGuardp->user4(true);
                itemp->rangep(retryGuardp);
            }
            hoistedp = AstNode::addNextNull(hoistedp, cexprp->unlinkFrBack());
        }
    }
    void visit(AstConstraintIf* nodep) override {
        // Outside a fold, this if's branches are folded here and m_constraintVars collects
        // their names for the constraint replacing it; a nested if adds to its parent's fold
        const bool foldOwner = !m_wantSingle;
        // Test handle nullness and its mode before visiting fields of an array element.
        // Inactive state guards must not register a size for an unconstrained row.
        if (foldOwner
            && (SmtUtil::nativeReceiverGuard(nodep)
                || (!nodep->condp()->user1()
                    && nodep->exists([](AstNodeFTaskRef*) { return true; }))
                || (!nodep->condp()->user1() && nodep->exists([this](AstCMethodHard* methodp) {
                       return methodp->method() == VCMethod::RANDOMIZER_SHAPE_AT
                              || SmtUtil::rowBasep(m_varNames, methodp, nullptr, true)
                              || SmtUtil::objectFieldArrayp(methodp);
                   })))) {
            FileLine* const fl = nodep->fileline();
            const auto takeBranch = [fl](AstNode* itemsp) {
                return SmtUtil::newItemsHolderp(fl,
                                                itemsp ? itemsp->unlinkFrBackWithNext() : nullptr);
            };
            AstBegin* const thenp = takeBranch(nodep->thensp());
            AstBegin* const elsep = takeBranch(nodep->elsesp());
            nodep->replaceWith(new AstIf{fl, nodep->condp()->unlinkFrBack(), thenp, elsep});
            {
                VL_RESTORER(m_objectElementBodyp);
                VL_RESTORER(m_foreachBodyp);
                VL_RESTORER_CLEAR(m_loopWrittenVars);
                if (nodep->user4()) {
                    m_objectElementBodyp = thenp;
                    // An indexed registration must also respect the element's type and mode.
                    if (m_foreachBodyp) m_foreachBodyp = thenp;
                }
                iterateAndNextNull(thenp->declsp());
            }
            SmtUtil::replaceWithLowered(thenp);
            iterateAndNextNull(elsep->declsp());
            SmtUtil::replaceWithLowered(elsep);
            VL_DO_DANGLING(pushDeletep(nodep), nodep);
            return;
        }
        if (foldOwner) {
            AstNodeExpr* const thenGuardp = newGuardp(nodep->condp(), false);
            AstNodeExpr* const elseGuardp = newGuardp(nodep->condp(), true);
            AstNode* hoistedp = nullptr;
            hoistSoft(nodep->thensp(), thenGuardp, hoistedp);
            hoistSoft(nodep->elsesp(), elseGuardp, hoistedp);
            VL_DO_DANGLING(thenGuardp->deleteTree(), thenGuardp);
            VL_DO_DANGLING(elseGuardp->deleteTree(), elseGuardp);
            if (hoistedp) nodep->addNextHere(hoistedp);
        }
        UASSERT_OBJ(!foldOwner || m_constraintVars.empty(), nodep,
                    "Constraint names of an earlier fold were not taken over");
        AstNodeExpr* newp = nullptr;
        FileLine* const fl = nodep->fileline();
        const auto branchp = [&](AstNode* itemsp, bool invert) {
            VL_RESTORER(m_rowGuardp);
            const RowGuard guard{m_rowGuardp, nodep->condp(), invert};
            m_rowGuardp = &guard;
            return editSingle(fl, itemsp);
        };
        AstNodeExpr* const thenp = branchp(nodep->thensp(), false);
        AstNodeExpr* const elsep = branchp(nodep->elsesp(), true);
        if (thenp && elsep) {
            newp = new AstCond{fl, nodep->condp()->unlinkFrBack(), thenp, elsep};
        } else if (thenp) {
            newp = new AstLogIf{fl, newGuardp(nodep->condp(), false), thenp};
        } else if (elsep) {
            newp = new AstLogIf{fl, newGuardp(nodep->condp(), true), elsep};
        }
        if (newp) {
            newp->dtypeSetBit();  // Result is boolean (prevents bare-var != 0 wrapping)
            newp->user1(true);  // Assume result-dependent
            AstConstraintExpr* const exprp = new AstConstraintExpr{fl, newp};
            nodep->replaceWith(exprp);
            // Iterated next (AstNode::iterateAndNext), and takes over the folded names
            if (foldOwner) m_foldTakerp = exprp;
        } else {
            nodep->unlinkFrBack();
        }
        VL_DO_DANGLING(nodep->deleteTree(), nodep);
    }
    void visit(AstGenBlock* nodep) override {
        // Dubious but this is what we used to do. Does that mean no randomzie
        // methods work under a generage block?
    }
    void visit(AstConstraintForeach* nodep) override {
        // Field registrations inside an object guard also depend on any inner loop indices.
        VL_RESTORER(m_objectElementBodyp);
        AstNodeStmt* setupp = nullptr;
        nodep->headerp()->foreach([&](AstMemberRef* fieldp) {
            if (!castDerivedReceiver(fieldp)) return;
            // Foreach can read its array expression repeatedly. Evaluate the downcast once.
            FileLine* const fl = fieldp->fileline();
            AstNodeExpr* const callp = fieldp->fromp()->unlinkFrBack();
            AstVar* const tmpp = new AstVar{fl, VVarType::BLOCKTEMP,
                                            m_uniqueNames.get("__Vreceiver"), callp->dtypep()};
            tmpp->funcLocal(true);
            if (m_inlineInitBlockp)
                m_inlineInitBlockp->addDeclsp(tmpp);
            else
                m_constrSetupTaskp->addDeclsp(tmpp);
            AstAssign* const assignp
                = new AstAssign{fl, new AstVarRef{fl, tmpp, VAccess::WRITE}, callp};
            // A folded constraint must remain a single expression. Evaluate the receiver
            // inside the expression's setup block, immediately before its loop.
            if (m_wantSingle) {
                setupp = AstNode::addNext(setupp, assignp);
            } else {
                nodep->addHereThisAsNext(assignp);
            }
            fieldp->fromp(new AstVarRef{fl, tmpp, VAccess::READ});
        });
        // Convert to plain foreach
        FileLine* const fl = nodep->fileline();

        if (!nodep->bodyp()) {
            nodep->unlinkFrBack();
        } else if (m_wantSingle) {
            VL_RESTORER(m_foreachBodyp);
            VL_RESTORER_CLEAR(m_loopWrittenVars);
            VL_RESTORER_COPY(m_foreachIdxVars);
            for (AstNode* const elemp : nodep->headerp()->elementspList()) {
                if (const AstVar* const varp = VN_CAST(elemp, Var)) m_foreachIdxVars.insert(varp);
            }
            // Holds the registrations that reference the indices
            AstBegin* const holderp = SmtUtil::newItemsHolderp(fl, nullptr);
            m_foreachBodyp = holderp;
            if (m_objectElementBodyp) m_objectElementBodyp = holderp;
            if (AstNodeExpr* const itemp = editSingle(fl, nodep->bodyp())) {
                AstVar* const textVarp = newTextVarp(nodep);
                AstNodeStmt* bodyp = newTermAppendp(fl, textVarp, itemp);
                if (AstNode* const regsp = holderp->declsp()) {
                    bodyp = VN_AS(regsp->unlinkFrBackWithNext()->addNext(bodyp), NodeStmt);
                }
                bodyp = prependDistPreamble(nodep, bodyp);
                nodep->replaceWith(newTextBuildp(
                    fl, textVarp, "", new AstForeach{fl, nodep->headerp()->unlinkFrBack(), bodyp},
                    newTextApplyp(fl, textVarp, "bvand", "#b1"), setupp));
                setupp = nullptr;
            } else {
                nodep->unlinkFrBack();  // The body folded to nothing, e.g. only empty sets.
            }
            VL_DO_DANGLING(holderp->deleteTree(), holderp);
        } else {
            VL_RESTORER(m_foreachBodyp);
            VL_RESTORER_CLEAR(m_loopWrittenVars);
            VL_RESTORER_COPY(m_foreachIdxVars);
            for (AstNode* const elemp : nodep->headerp()->elementspList()) {
                if (const AstVar* const varp = VN_CAST(elemp, Var)) m_foreachIdxVars.insert(varp);
            }
            AstBegin* const holderp
                = SmtUtil::newItemsHolderp(fl, nodep->bodyp()->unlinkFrBackWithNext());
            m_foreachBodyp = holderp;
            if (m_objectElementBodyp) m_objectElementBodyp = holderp;
            AstNodeStmt* const bodyp = prependDistPreamble(nodep, holderp);
            nodep->replaceWith(
                new AstBegin{fl, m_uniqueNames.get("__VrandBlock"),
                             new AstForeach{fl, nodep->headerp()->unlinkFrBack(), bodyp}, true});
            iterateAndNextNull(holderp->declsp());
            SmtUtil::replaceWithLowered(holderp);
        }
        if (setupp) VL_DO_DANGLING(setupp->deleteTree(), setupp);
        UASSERT_OBJ(!nodep->precondsp(), nodep, "Dist bucket preamble not injected into foreach");
        VL_DO_DANGLING(nodep->deleteTree(), nodep);
    }
    static bool isStateSize(const AstNodeExpr* exprp) {
        const AstCMethodHard* const methodp = VN_CAST(exprp, CMethodHard);
        if (!methodp) return false;
        if (methodp->method() == VCMethod::ASSOC_SIZE) return true;
        if (methodp->method() != VCMethod::DYN_SIZE) return false;
        // A size reached through a non-rand handle is fixed for this solve.
        return SmtUtil::hasStateContainer(methodp->fromp());
    }
    void visit(AstConstraintBefore* nodep) override {
        // Generate solveBefore() calls for each (lhs, rhs) variable pair.
        // Do NOT iterate children -- these are variable references, not constraint expressions.
        FileLine* const fl = nodep->fileline();
        AstNodeModule* const genModp = VN_AS(m_genp->user2p(), NodeModule);

        for (AstNodeExpr* const lhsp : nodep->lhsspList()) {
            if (isStateSize(lhsp)) continue;
            AstNodeExpr* const lhsTestp = buildSolveBeforeNameExpr(fl, lhsp);
            if (!lhsTestp) {
                lhsp->v3fatalSrc("Unexpected expression type in solve...before lhs");
                continue;
            }
            VL_DO_DANGLING(lhsTestp->deleteTree(), lhsTestp);
            for (AstNodeExpr* const rhsp : nodep->rhsspList()) {
                if (isStateSize(rhsp)) continue;
                AstNodeExpr* const rhsNamep = buildSolveBeforeNameExpr(fl, rhsp);
                if (!rhsNamep) {
                    rhsp->v3fatalSrc("Unexpected expression type in solve...before rhs");
                    continue;
                }
                AstCMethodHard* const callp = new AstCMethodHard{
                    fl, new AstVarRef{fl, genModp, m_genp, VAccess::READWRITE},
                    VCMethod::RANDOMIZER_SOLVE_BEFORE};
                callp->dtypeSetVoid();
                callp->addPinsp(buildSolveBeforeNameExpr(fl, lhsp));
                callp->addPinsp(rhsNamep);
                nodep->addHereThisAsNext(callp->makeStmt());
            }
        }
        VL_DO_DANGLING(nodep->unlinkFrBack()->deleteTree(), nodep);
    }
    void visit(AstConstraintUnique* nodep) override {
        FileLine* const fl = nodep->fileline();

        AstBegin* registrationp = nullptr;
        AstVar* const genVarp
            = m_inlineInitBlockp ? m_genp : SmtUtil::getRandomGenerator(m_classp);
        UASSERT_OBJ(genVarp, nodep, "No generator variable");
        AstNodeModule* const genModp
            = m_inlineInitBlockp ? nullptr : VN_AS(genVarp->user2p(), NodeModule);
        const auto genVarRefp = [&](VAccess access) -> AstVarRef* {
            return genModp ? new AstVarRef{fl, genModp, genVarp, access}
                           : new AstVarRef{fl, genVarp, access};
        };

        // Registration calls emitted where the unique statement stood, so they end up
        // in the constraint setup task and re-run on every randomize()
        AstNode* setupStmtsp = nullptr;
        std::map<std::string, const AstVar*> guardedNames;
        for (AstNodeExpr* const itemp : nodep->rangespList()) {
            if (AstVarRef* const varRefp = VN_CAST(itemp, VarRef)) {
                AstVar* const varp = varRefp->varp();
                const std::string varName = m_varNames.name(varp);
                AstNodeModule* const varModp = VN_AS(varp->user2p(), NodeModule);
                UASSERT_OBJ(varModp, nodep, "varp has no NodeModule set");
                AstNodeDType* const dtypep = varp->dtypep()->skipRefp();

                const static auto dynDTypeSupported
                    = [](const AstNodeDType* const dtypep) -> bool {
                    return VN_IS(dtypep, DynArrayDType) || VN_IS(dtypep, QueueDType)
                           || VN_IS(dtypep, AssocArrayDType);
                };

                // Establish it is an array before asking for its element type
                uint64_t elemWidth;
                uint32_t staticSize = 0;  // Element count, zero when only known at run time
                if (const AstUnpackArrayDType* const up = VN_CAST(dtypep, UnpackArrayDType)) {
                    const AstRange* const rangep = up->rangep();
                    UASSERT_OBJ(rangep && VN_IS(rangep->leftp(), Const)
                                    && VN_IS(rangep->rightp(), Const),
                                nodep, "Unpack array does not have a constant range");
                    staticSize = up->elementsConst();
                    for (const AstNodeDType* subp = up->subDTypep()->skipRefp();
                         const AstUnpackArrayDType* const subUp = VN_CAST(subp, UnpackArrayDType);
                         subp = subUp->subDTypep()->skipRefp()) {
                        staticSize *= subUp->elementsConst();
                    }
                    if (staticSize > 100) {
                        nodep->v3warn(
                            CONSTRAINTIGN,
                            "Unsupported: Unique constraint on static arrays of size > 100");
                        continue;
                    }
                } else if (!dynDTypeSupported(dtypep)) {
                    nodep->v3warn(CONSTRAINTIGN, "Unsupported: Unique constraint on "
                                                     << dtypep->prettyDTypeName(false));
                    continue;
                }

                // The distinct expression covers the leaf elements of all unpacked dimensions
                bool singleton = !nodep->rangesp()->nextp();
                const AstNodeDType* wildp = nullptr;
                for (const AstNodeDType* dimp = dtypep; dimp->isNonPackedArray();
                     dimp = dimp->subDTypep()->skipRefp()) {
                    if (VN_IS(dimp, WildcardArrayDType)) wildp = dimp;
                    const AstUnpackArrayDType* const up = VN_CAST(dimp, UnpackArrayDType);
                    singleton &= up && up->elementsConst() == 1;
                }
                if (wildp) {
                    nodep->v3warn(CONSTRAINTIGN, "Unsupported: Unique constraint on "
                                                     << wildp->prettyDTypeName(false));
                    continue;
                }
                if (m_wantSingle && singleton) continue;
                const AstNodeDType* const leafp = SmtUtil::arrayElementDTypep(dtypep);
                elemWidth = static_cast<uint64_t>(leafp->width());
                const uint32_t unpackedDims = dtypep->dimensions(false).second;

                // Array bounds and associative keys may change between solves.
                // Register each operand in the same setup pass that reads its current shape.
                const bool perSetup = m_inlineInitBlockp || m_constrSetupTaskp;
                const bool alreadyWritten = m_wantSingle ? guardedNames.count(varName) != 0
                                            : perSetup
                                                ? !m_inlineWrittenVars.insert(varName).second
                                                : varp->user3();
                if (!alreadyWritten) {
                    varp->user3(true);
                    // Convert to C string
                    AstNodeExpr* const varnamep
                        = new AstCExpr{fl, AstCExpr::Pure{}, "\"" + varName + "\"", varp->width()};

                    AstCMethodHard* const writeVarCallp = new AstCMethodHard{
                        fl, genVarRefp(VAccess::READ), VCMethod::RANDOMIZER_WRITE_VAR};
                    AstVarRef* const argVarRefp = new AstVarRef{fl, varp, VAccess::READ};
                    if (m_classp) argVarRefp->classOrPackagep(varModp);
                    writeVarCallp->addPinsp(argVarRefp);
                    writeVarCallp->addPinsp(new AstConst{fl, AstConst::Unsized64{}, elemWidth});
                    writeVarCallp->addPinsp(varnamep);
                    writeVarCallp->addPinsp(new AstConst{fl, unpackedDims});
                    const RandomizeMode randMode = {.asUQuad = varp->user1()};
                    if (randMode.usesMode) {
                        writeVarCallp->addPinsp(
                            new AstConst{fl, AstConst::Unsized64{}, randMode.index});
                    }
                    writeVarCallp->dtypeSetVoid();
                    if (!registrationp) {
                        if (m_wantSingle) {
                            registrationp = new AstBegin{fl, m_uniqueNames.get("__VuniqueSetup"),
                                                         nullptr, true};
                        } else if (m_inlineInitBlockp) {
                            registrationp = m_inlineInitBlockp;
                        } else {
                            AstNodeFTask* const taskp
                                = m_constrSetupTaskp
                                      ? m_constrSetupTaskp
                                      : VN_AS(m_memberMap.findMember(m_classp, "new"), NodeFTask);
                            registrationp = newInitBlockp(taskp);
                        }
                    }
                    registrationp->addStmtsp(writeVarCallp->makeStmt());
                }

                // A solver-sized container is resized between solve passes; joining the
                // size-constrained set gets its element table refreshed in between
                if (varp->user4p() && m_sizeConstrainedArraysp) {
                    m_sizeConstrainedArraysp->insert(varp);
                }

                const AstVar* const sizep = VN_CAST(varp->user4p(), Var);
                if (m_wantSingle) {
                    guardedNames.emplace(varName, sizep);
                    m_constraintVars.insert(varName);
                    continue;
                }

                AstNodeExpr* const namep = new AstConst{fl, AstConst::String{}, varName};
                AstCMethodHard* const randUniqueCallp = new AstCMethodHard{
                    fl, genVarRefp(VAccess::READ), VCMethod::RANDOMIZER_UNIQUE, namep};
                randUniqueCallp->dtypep(nodep->findVoidDType());
                randUniqueCallp->addPinsp(new AstConst{fl, *m_uniqueConstraintIdp});
                randUniqueCallp->addPinsp(
                    new AstConst{fl, AstConst::String{}, sizep ? sizep->name() : ""});
                setupStmtsp = AstNode::addNext(setupStmtsp, new AstStmtExpr{fl, randUniqueCallp});
            }
        }
        ++(*m_uniqueConstraintIdp);
        if (!guardedNames.empty()) {
            // Keep the entire group inside the guard. Use the actual keys and lengths
            // of the arrays registered for this solve, including nested containers.
            std::string operands = "{";
            for (const auto& entry : guardedNames) {
                if (operands.size() > 1) operands += ", ";
                operands += "{\"" + entry.first + "\"";
                operands += entry.second ? ", \"" + entry.second->name() + "\"" : ", nullptr";
                operands += "}";
            }
            operands += "}";
            AstCMethodHard* const groupp = new AstCMethodHard{
                fl, genVarRefp(VAccess::READWRITE), VCMethod::RANDOMIZER_UNIQUE_EXPR,
                new AstConst{fl, AstConst::BitTrue{}, m_needOrder}};
            // A runtime-sized group only reads the members which contribute elements.
            if (m_needOrder) m_foldOrder.dynamic = true;
            groupp->addPinsp(new AstCExpr{fl, AstCExpr::Pure{}, operands});
            groupp->dtypeSetString();
            AstSFormatF* const newp
                = new AstSFormatF{fl, "%s", false, new AstExprStmt{fl, registrationp, groupp}};
            nodep->replaceWith(newp);
            VL_DO_DANGLING(pushDeletep(nodep), nodep);
            return;
        }
        if (setupStmtsp) nodep->addHereThisAsNext(setupStmtsp);
        nodep->unlinkFrBack();
        VL_DO_DANGLING(pushDeletep(nodep), nodep);
    }

    // State values become SMT literals. Record members directly named in the HDL before
    // folding them, omitting the enclosing constraint-if and implicit foreach indices.
    void collectSoftStateVariables(AstNodeExpr* exprp, std::set<std::string>& vars) {
        while (const AstLogIf* const guardp = VN_CAST(exprp, LogIf)) {
            if (!guardp->user4()) break;
            exprp = guardp->rhsp();
        }
        exprp->foreach([&](AstVarRef* refp) {
            if (!refp->varp()->isClassMember()) return;
            AstNodeExpr* pathp = refp;
            while (AstMemberRef* const memberp = VN_CAST(pathp->backp(), MemberRef)) {
                if (memberp->fromp() != pathp) break;
                pathp = memberp;
            }
            if (AstMemberRef* const memberp = VN_CAST(pathp, MemberRef)) {
                if (!memberp->varp()->rand().isRandomizable())
                    vars.insert(buildMemberPath(memberp));
            } else if (!refp->varp()->rand().isRandomizable()) {
                vars.insert(m_varNames.name(refp));
            }
        });
    }
    void visit(AstConstraintExpr* nodep) override {
        // IEEE 1800-2023 18.5.13: 'disable soft' is a meta-level directive on
        // the constraint graph. Hoisted directives carry their enclosing guard and
        // retain their order relative to the surrounding soft constraints.
        // Outside a fold this constraint is emitted here with only its own names: those it
        // records, plus the folded names when it replaces an if (see visit(AstConstraintIf*))
        std::set<std::string> vars;
        OrderReads order;
        if (!m_wantSingle) {
            if (nodep == m_foldTakerp) {
                vars.swap(m_constraintVars);
                std::swap(order, m_foldOrder);
                m_foldTakerp = nullptr;
            }
            UASSERT_OBJ(m_constraintVars.empty(), nodep,
                        "Constraint names carried over from another constraint");
        }
        VL_RESTORER(m_orderp);
        m_orderp = m_needOrder ? (m_wantSingle ? &m_foldOrder : &order) : nullptr;
        VL_RESTORER(m_constraintVarsp);
        m_constraintVarsp = m_wantSingle ? &m_constraintVars : &vars;
        if (nodep->isDisableSoft()) {
            nodep->replaceWith(buildDisableSoftCallStmt(nodep));
            VL_DO_DANGLING(nodep->deleteTree(), nodep);
            return;
        }
        VL_RESTORER(m_inSoft);
        m_inSoft = nodep->isSoft();
        if (m_inSoft) collectSoftStateVariables(nodep->exprp(), *m_constraintVarsp);
        // IEEE 1800-2023 18.5.1: A bare expression used as a constraint is
        // implicitly treated as "expr != 0" when wider than 1 bit.
        // Must wrap before iterateChildren, which converts to SMT format.
        {
            AstNodeExpr* const exprp = nodep->exprp();
            if (exprp->width() > 1) {
                FileLine* const fl = exprp->fileline();
                const V3Number numZero{fl, exprp->width(), 0};
                AstNodeExpr* const neqp
                    = new AstNeq{fl, exprp->unlinkFrBack(), new AstConst{fl, numZero}};
                neqp->user1(true);  // Mark as rand-dependent for SMT path
                nodep->exprp(neqp);
            }
        }
        if (AstNodeExpr* const validp = newIndexValidp(nodep->exprp())) {
            AstNodeExpr* const andp
                = new AstLogAnd{nodep->fileline(), validp, nodep->exprp()->unlinkFrBack()};
            andp->dtypeSetBit();
            andp->user1(true);
            nodep->exprp(andp);
        }
        // Save the bucket alternatives before converting the main preference. Only that
        // main expression records variable names, solve ordering and soft references.
        AstDistItem* const retriesp
            = nodep->retrysp() ? nodep->retrysp()->unlinkFrBackWithNext() : nullptr;
        AstNodeExpr* const ticketp = nodep->ticketp() ? nodep->ticketp()->unlinkFrBack() : nullptr;
        AstNodeExpr* const targetp = nodep->targetp() ? nodep->targetp()->unlinkFrBack() : nullptr;
        iterateChildren(nodep);
        if (m_wantSingle) {
            UASSERT_OBJ(!retriesp, nodep,
                        "Weighted preference folded into an unrelated constraint");
            nodep->replaceWith(nodep->exprp()->unlinkFrBack());
            VL_DO_DANGLING(nodep->deleteTree(), nodep);
            return;
        }
        // Emit as soft or hard constraint per IEEE 1800-2023 18.5.13
        const VCMethod method = nodep->isDistChoice() ? VCMethod::RANDOMIZER_DIST
                                : nodep->isSoft()     ? VCMethod::RANDOMIZER_SOFT
                                                      : VCMethod::RANDOMIZER_HARD;
        AstCMethodHard* const callp = new AstCMethodHard{
            nodep->fileline(),
            new AstVarRef{nodep->fileline(), VN_AS(m_genp->user2p(), NodeModule), m_genp,
                          VAccess::READWRITE},
            method, nodep->exprp()->unlinkFrBack()};
        callp->dtypeSetVoid();
        if (nodep->isDistChoice()) {
            callp->addPinsp(
                new AstConst{nodep->fileline(), AstConst::BitTrue{}, nodep->isSoftDistChoice()});
        }
        callp->addPinsp(
            new AstCExpr{nodep->fileline(), AstCExpr::Pure{}, constraintVarsList(vars)});
        // Pass filename, lineno, and source as separate arguments
        // This allows EmitC to call protect() on filename, similar to VL_STOP
        // Add filename parameter
        callp->addPinsp(new AstCExpr{nodep->fileline(), AstCExpr::Pure{},
                                     "\"" + nodep->fileline()->filename() + "\""});
        // Add line number parameter
        const uint32_t lineno = static_cast<uint32_t>(nodep->fileline()->lineno());
        callp->addPinsp(new AstConst{nodep->fileline(), lineno});
        // Add source text parameter (empty if --protect-ids to avoid source leakage)
        std::string prettyText;
        if (!v3Global.opt.protectIds()) {
            prettyText = nodep->fileline()->prettySource();
            size_t pos = 0;
            while ((pos = prettyText.find('"', pos)) != std::string::npos) {
                prettyText.insert(pos, "\\");
                pos += std::strlen("\\\"");
            }
        }
        callp->addPinsp(
            new AstCExpr{nodep->fileline(), AstCExpr::Pure{}, "\"" + prettyText + "\""});
        // Direct names normally share the existing literal list. Only emit a separate
        // list when function argument depth, runtime paths or soft guards make it differ.
        if (m_needOrder
            && (order.dynamic || order.names.size() != vars.size()
                || !std::equal(order.names.begin(), order.names.end(), vars.begin(),
                               [](const auto& read, const string& var) {
                                   return !read.first && read.second == var;
                               }))) {
            callp->addPinsp(new AstCExpr{nodep->fileline(), AstCExpr::Pure{}, orderList(order)});
        }
        if (retriesp) {
            VL_RESTORER(m_orderp);
            VL_RESTORER(m_inSoft);
            m_orderp = nullptr;
            m_inSoft = false;
            const auto addValue = [](AstCExpr* listp, AstNodeExpr* valuep) {
                if (valuep->width() > 64) listp->add("{" + cvtToStr(valuep->widthWords()) + ", ");
                listp->add(valuep);
                if (valuep->width() > 64) listp->add("}");
            };
            unsigned count = 0;
            for (AstDistItem* itemp = retriesp; itemp; itemp = VN_AS(itemp->nextp(), DistItem))
                ++count;
            AstCExpr* const listp
                = new AstCExpr{nodep->fileline(), AstCExpr::Pure{},
                               "std::array<VlRandomizer::DistItem, " + cvtToStr(count) + ">{{"};
            for (AstDistItem* itemp = retriesp; itemp; itemp = VN_AS(itemp->nextp(), DistItem)) {
                if (itemp != retriesp) listp->add(", ");
                listp->add("{");
                AstNodeExpr* termp = itemp->rangep()->unlinkFrBack();
                if (AstNodeExpr* const validp = newIndexValidp(termp)) {
                    termp = new AstLogAnd{itemp->fileline(), validp, termp};
                    termp->dtypeSetBit();
                    termp->user1(true);
                }
                listp->add(VN_AS(iterateSubtreeReturnEdits(termp), NodeExpr));
                listp->add(", ");
                addValue(listp, itemp->weightp()->unlinkFrBack());
                if (AstNodeExpr* const countp = itemp->countp()) {
                    listp->add(", " + cvtToStr(countp->width() - 1) + ", ");
                    if (countp->user1()) {
                        const int bits = countp->width();
                        listp->add("{");
                        listp->add(
                            VN_AS(iterateSubtreeReturnEdits(countp->unlinkFrBack()), NodeExpr));
                        listp->add(", " + cvtToStr(bits) + "}");
                    } else {
                        addValue(listp, countp->unlinkFrBack());
                    }
                    listp->add(itemp->isWhole() ? ", true" : ", false");
                }
                listp->add("}");
            }
            listp->add("}}");
            callp->addPinsp(listp);
            AstCExpr* const argp = new AstCExpr{nodep->fileline(), AstCExpr::Pure{}, ""};
            addValue(argp, ticketp);
            callp->addPinsp(argp);
            // Unsized bounds commonly widen the target. Width adaptation and other unary
            // operations still depend on exactly the same solve-before variable.
            AstNodeExpr* basep = targetp;
            while (const AstNodeUniop* const unop = VN_CAST(basep, NodeUniop))
                basep = unop->lhsp();
            if (AstNodeExpr* const namep = buildSolveBeforeNameExpr(nodep->fileline(), basep)) {
                callp->addPinsp(namep);
            }
            VL_DO_DANGLING(pushDeletep(targetp), targetp);
            VL_DO_DANGLING(pushDeletep(retriesp), retriesp);
        }
        AstNodeStmt* stmtp = callp->makeStmt();
        if (m_rowDepth || m_elemSetText || !m_reducedSizes.empty()) {
            // Element terms expand using the current array bounds; rebuild them after resize.
            AstCExpr* const phasep = new AstCExpr{nodep->fileline()};
            phasep->dtypeSetBit();
            phasep->add(new AstVarRef{nodep->fileline(), VN_AS(m_genp->user2p(), NodeModule),
                                      m_genp, VAccess::READ});
            if (m_elemSetText) {
                phasep->add(".sizePhase()");
            } else {
                phasep->add(".sizingAny(" + constraintVarsList(m_reducedSizes) + ")");
                if (m_rowDepth) {
                    phasep->add(" || ");
                    phasep->add(new AstVarRef{nodep->fileline(),
                                              VN_AS(m_genp->user2p(), NodeModule), m_genp,
                                              VAccess::READ});
                    phasep->add(".beforeRowDepth(" + cvtToStr(m_rowDepth) + ")");
                }
            }
            m_rowDepth = 0;
            m_elemSetText = false;
            m_reducedSizes.clear();
            stmtp = new AstIf{nodep->fileline(), new AstLogNot{nodep->fileline(), phasep}, stmtp};
        }
        nodep->replaceWith(stmtp);
        VL_DO_DANGLING(nodep->deleteTree(), nodep);
    }
    void visit(AstDynArraySel* nodep) override { visitElementSel(nodep); }
    void visit(AstQueueSel* nodep) override {
        if (!nodep->fromBack() || isStateSelRandIndex(nodep)) {
            visitElementSel(nodep);
            return;
        }
        if (nodep->user1()) {
            nodep->v3warn(CONSTRAINTIGN,
                          "Unsupported: randomizing this expression, treating as state");
            nodep->user1(false);
        }
        editFormat(nodep);
    }
    AstNodeExpr* newSizedMembershipTerm(FileLine* fl, const std::string& arrayName,
                                        const std::string& sizeName, AstNodeExpr* elementp,
                                        AstNodeExpr* valuep) {
        // A size solve operates on the possible indices, before storage is resized.
        const bool sign = elementp->isSigned() && valuep->isSigned();
        const int width = std::max(elementp->width(), valuep->width());
        auto extend = [&](const std::string& expr, int origWidth) {
            if (origWidth == width) return expr;
            return "((_ " + std::string{sign ? "sign_extend " : "zero_extend "}
                   + cvtToStr(width - origWidth) + ") " + expr + ")";
        };
        const std::string idx = "__VmemberIdx";
        const std::string fmt
            = "(and (bvult " + idx + " " + sizeName
              + ") (= " + extend("(select " + arrayName + " " + idx + ")", elementp->width()) + " "
              + extend("%s", valuep->width()) + "))";
        AstNodeExpr* const keyp
            = VN_AS(iterateSubtreeReturnEdits(valuep->cloneTree(false)), NodeExpr);
        AstCExpr* const termp = new AstCExpr{fl};
        termp->dtypeSetString();
        termp->add(
            new AstVarRef{fl, VN_AS(m_genp->user2p(), NodeModule), m_genp, VAccess::READWRITE});
        termp->add(".membershipTerm(");
        termp->add(new AstSFormatF{fl, fmt, false, keyp});
        termp->add(")");
        return termp;
    }
    void visit(AstCMethodHard* nodep) override {
        if (editFormat(nodep)) return;
        FileLine* const fl = nodep->fileline();

        if (nodep->method() == VCMethod::RANDOMIZER_BOUND_INDEX) {
            const std::string suffix
                = nodep->pinsp() ? cvtToStr(VN_AS(nodep->pinsp(), Const)->toUInt()) : "";
            nodep->replaceWith(new AstSFormatF{fl, "__VforeachIdx" + suffix, false, nullptr});
            pushDeletep(nodep);
            return;
        }
        if (nodep->method() == VCMethod::RANDOMIZER_SHAPE_AT) {
            AstCExpr* const callp = new AstCExpr{fl};
            callp->dtypeSetString();
            callp->add(new AstVarRef{fl, VN_AS(m_genp->user2p(), NodeModule), m_genp,
                                     VAccess::READWRITE});
            callp->add(".shapeAt(");
            callp->add(nodep->fromp()->unlinkFrBack());
            callp->add(", ");
            callp->add(VN_AS(iterateSubtreeReturnEdits(nodep->pinsp()->unlinkFrBack()), NodeExpr));
            callp->add(", {");
            bool first = true;
            while (AstNodeExpr* const indexp = nodep->pinsp()) {
                if (!first) callp->add(", ");
                first = false;
                callp->add("{");
                callp->add(VN_AS(iterateSubtreeReturnEdits(indexp->unlinkFrBack()), NodeExpr));
                AstConst* const capacityp = VN_AS(nodep->pinsp(), Const);
                callp->add(", " + cvtToStr(capacityp->toUInt()) + "U}");
                pushDeletep(capacityp->unlinkFrBack());
            }
            callp->add("})");
            nodep->replaceWith(new AstSFormatF{fl, "%s", false, callp});
            pushDeletep(nodep);
            return;
        }
        if (nodep->method() == VCMethod::RANDOMIZER_BOUND_EACH) {
            VL_RESTORER(m_boundRank);
            m_boundRank = nodep->pinsp() ? VN_AS(nodep->pinsp(), Const)->toUInt() : 0;
            AstNodeExpr* const termp
                = VN_AS(iterateSubtreeReturnEdits(nodep->fromp()->unlinkFrBack()), NodeExpr);
            AstCExpr* const callp = new AstCExpr{fl};
            callp->dtypeSetString();
            callp->add(new AstVarRef{fl, VN_AS(m_genp->user2p(), NodeModule), m_genp,
                                     VAccess::READWRITE});
            callp->add(".foreachSizeTerm(");
            callp->add(termp);
            if (nodep->pinsp()) {
                callp->add(", " + cvtToStr(VN_AS(nodep->pinsp(), Const)->toUInt()));
            }
            callp->add(")");
            nodep->replaceWith(new AstSFormatF{fl, "%s", false, callp});
            pushDeletep(nodep);
            return;
        }
        if (nodep->method() == VCMethod::RANDOMIZER_SIZE_USE) {
            AstNodeExpr* const namep
                = VN_AS(iterateSubtreeReturnEdits(nodep->fromp()->unlinkFrBack()), NodeExpr);
            AstNodeExpr* guardp;
            {
                // The guard is copied from its original occurrence. Its names belong to
                // that occurrence, including when a later directive disables this soft.
                VL_RESTORER(m_inSoftGuard);
                m_inSoftGuard = true;
                VL_RESTORER(m_orderp);
                m_orderp = nullptr;
                VL_RESTORER(m_conditionp);
                m_conditionp = nullptr;
                guardp
                    = VN_AS(iterateSubtreeReturnEdits(nodep->pinsp()->unlinkFrBack()), NodeExpr);
                guardp = wrapWithCond(guardp, m_conditionp, 1);
            }
            AstCExpr* const callp = new AstCExpr{fl};
            callp->dtypeSetString();
            callp->add(new AstVarRef{fl, VN_AS(m_genp->user2p(), NodeModule), m_genp,
                                     VAccess::READWRITE});
            callp->add(".scopeSizeUse(");
            callp->add(namep);
            callp->add(", ");
            callp->add(guardp);
            callp->add(m_inSoft && !m_inSoftGuard ? ", true)" : ", false)");
            nodep->replaceWith(new AstSFormatF{fl, "%s", false, callp});
            pushDeletep(nodep);
            return;
        }
        std::vector<AstNodeExpr*> indices;
        AstNodeExpr* const rowBasep = SmtUtil::rowBasep(m_varNames, nodep, &indices, true);
        if (rowBasep || SmtUtil::objectFieldArrayp(nodep)) {
            AstNodeExpr* const basep = rowBasep ? rowBasep : nodep->fromp();
            AstCExpr* const callp = new AstCExpr{fl};
            callp->dtypeSetString();
            callp->add(new AstVarRef{fl, VN_AS(m_genp->user2p(), NodeModule), m_genp,
                                     VAccess::READWRITE});
            const size_t depth = SmtUtil::rowSolveDepth(basep, indices.size());
            const bool soft = m_inSoft && !m_inSoftGuard;
            const bool symbolic = rowBasep
                                  && std::any_of(indices.begin(), indices.end(),
                                                 [](AstNodeExpr* p) { return p->user1() != 0; });
            const bool optional = soft || m_rowGuardp || symbolic;
            const AstVarRef* const rootp = VN_CAST(rowBasep, VarRef);
            bool future = symbolic || (soft && rootp && !m_foreachBodyp);
            std::string capacities;
            if (future) {
                AstNodeDType* dtp = rootp->dtypep()->skipRefp();
                for (size_t i = 0; i < depth; ++i) {
                    if (!VN_IS(dtp, DynArrayDType) && !VN_IS(dtp, QueueDType)) {
                        future = false;
                        break;
                    }
                    dtp = dtp->subDTypep()->skipRefp();
                    const AstQueueDType* const queuep = VN_CAST(dtp, QueueDType);
                    uint32_t capacity = 0;
                    if (queuep && queuep->boundp()
                        && queuep->boundConst() < std::numeric_limits<int32_t>::max()) {
                        capacity = static_cast<uint32_t>(queuep->boundConst()) + 1;
                    }
                    if (i) capacities += ", ";
                    capacities += cvtToStr(capacity) + "U";
                }
            }
            if (future) {
                const AstVar* const sizep = VN_CAST(rootp->varp()->user4p(), Var);
                callp->add(std::string{symbolic ? ".selectedRowSizeAt(\"" : ".softRowSizeAt(\""}
                           + (sizep ? sizep->name() : std::string{}) + "\", {" + capacities
                           + "}, ");
            } else {
                callp->add(optional ? ".optionalRowSizeAt(" : ".rowSizeAt(");
            }
            if (optional) {
                if (AstNodeExpr* const guardp = rowGuardTerm(fl)) {
                    callp->add(guardp);
                } else {
                    callp->add("\"#b1\"");
                }
                callp->add(", ");
                if (symbolic) {
                    callp->add(soft ? "true" : "false");
                } else if (soft) {
                    callp->add(buildNamePrefix(fl, nodep->fromp()));
                } else {
                    callp->add("\"\"");
                }
                callp->add(", ");
            }
            if (rootp) {
                callp->add(new AstConst{fl, AstConst::String{}, m_varNames.name(rootp->varp())});
            } else {
                callp->add("\"\"");
            }
            callp->add(", " + cvtToStr(depth) + ", ");
            if (AstNodeExpr* const gatep = enabledMemberPath(basep)) {
                callp->add(gatep);
            } else {
                callp->add("true");
            }
            callp->add(", ");
            AstNodeExpr* const storagep = basep->cloneTree(false);
            if (AstVarRef* const refp = VN_CAST(storagep, VarRef))
                refp->access(VAccess::READWRITE);
            if (AstMemberRef* const fieldp = VN_CAST(storagep, MemberRef)) {
                castDerivedReceiver(fieldp);
            }
            callp->add(storagep);
            for (auto it = indices.rbegin(); it != indices.rend(); ++it) {
                callp->add(", ");
                AstNodeExpr* const indexp = (*it)->cloneTreePure(false);
                callp->add(symbolic ? VN_AS(iterateSubtreeReturnEdits(indexp), NodeExpr) : indexp);
            }
            callp->add(")");
            if (!future) m_rowDepth = std::max(m_rowDepth, depth);
            nodep->replaceWith(orderReference(callp));
            VL_DO_DANGLING(pushDeletep(nodep), nodep);
            return;
        }
        if (nodep->method() == VCMethod::ARRAY_INSIDE) {
            const bool randArr = nodep->fromp()->user1();
            const AstNodeDType* const arrDtp = nodep->fromp()->dtypep()->skipRefp();
            std::string arrayName;
            std::string sizeName;
            if (randArr && (VN_IS(arrDtp, DynArrayDType) || VN_IS(arrDtp, QueueDType))) {
                if (const AstVarRef* const refp = VN_CAST(nodep->fromp(), VarRef)) {
                    arrayName = m_varNames.name(refp);
                    sizeName = SmtUtil::sizeVarName(m_varNames, refp->varp());
                } else if (const AstMemberRef* const refp = VN_CAST(nodep->fromp(), MemberRef)) {
                    arrayName = buildMemberPath(refp);
                    sizeName = SmtUtil::sizeVarName(m_varNames, refp);
                }
            }
            if (randArr && sizeName.empty() && !VN_IS(arrDtp, UnpackArrayDType)) {
                m_elemSetText = true;
            }
            AstNodeExpr* const gatep
                = sizeName.empty() ? nullptr : enabledMemberPath(nodep->fromp());
            AstNodeDType* idxDtp;
            if (const AstAssocArrayDType* const adtp = VN_CAST(arrDtp, AssocArrayDType)) {
                idxDtp = adtp->keyDTypep();
            } else if (VN_IS(arrDtp, WildcardArrayDType)) {
                idxDtp = nodep->findStringDType();
            } else {
                idxDtp = nodep->findIntDType();
            }
            AstVar* const newVarp = new AstVar{fl, VVarType::BLOCKTEMP, "__Vinside", idxDtp};
            AstNodeExpr* const idxRefp = new AstVarRef{nodep->fileline(), newVarp, VAccess::READ};
            AstForeachHeader* const headerp
                = new AstForeachHeader{fl, nodep->fromp()->cloneTreePure(false), newVarp};
            AstNodeExpr* selp = newSel(nodep->fileline(), nodep->fromp()->unlinkFrBack(), idxRefp);
            selp->user1(randArr);
            AstNodeExpr* const valuep = nodep->pinsp()->unlinkFrBack();
            AstNodeExpr* symbolicp = nullptr;
            AstNodeExpr* samplingp = nullptr;
            if (!sizeName.empty()) {
                symbolicp = newSizedMembershipTerm(fl, arrayName, sizeName, selp, valuep);
                AstCExpr* const choosep = new AstCExpr{fl};
                choosep->dtypeSetBit();
                choosep->add(new AstVarRef{fl, VN_AS(m_genp->user2p(), NodeModule), m_genp,
                                           VAccess::READWRITE});
                choosep->add(".sizingAny({\"" + sizeName + "\"})");
                samplingp = gatep ? static_cast<AstNodeExpr*>(new AstLogAnd{fl, gatep, choosep})
                                  : choosep;
            }
            if (valuep->width() > selp->width()) {
                // Equality sign-extends only when both operands are signed (IEEE 11.8.1).
                const bool isSigned = selp->isSigned() && valuep->isSigned();
                selp = isSigned
                           ? static_cast<AstNodeExpr*>(new AstExtendS{fl, selp, valuep->width()})
                           : static_cast<AstNodeExpr*>(new AstExtend{fl, selp, valuep->width()});
                selp->user1(randArr);
            }
            AstNode* const itemp = new AstEq{fl, selp, valuep};
            itemp->user1(true);

            AstVar* const textVarp = newTextVarp(nodep);
            AstStmtExpr* const appendp
                = newTermAppendp(fl, textVarp, VN_AS(iterateSubtreeReturnEdits(itemp), NodeExpr));
            AstNodeExpr* resultp
                = newTextBuildp(fl, textVarp, "", new AstForeach{fl, headerp, appendp},
                                newTextApplyp(fl, textVarp, "bvor", "#b0"));
            if (symbolicp) {
                resultp = new AstSFormatF{fl, "%s", false,
                                          new AstCond{fl, samplingp, symbolicp, resultp}};
            }
            nodep->replaceWith(resultp);
            VL_DO_DANGLING(nodep->deleteTree(), nodep);
            return;
        }

        // Array reduction methods (sum, product, and, or, xor)
        if (isArrayReduction(nodep->method())) {

            AstWith* const withp = nodep->withp();

            // IEEE 1800-2023 18.5.7.2 orders a reduction after the size of its own array.
            const AstNodeDType* const arrayDtp = nodep->fromp()->dtypep()->skipRefp();
            if (nodep->fromp()->user1()
                && (VN_IS(arrayDtp, DynArrayDType) || VN_IS(arrayDtp, QueueDType))) {
                const AstNodeExpr* basep = nodep->fromp();
                while (SmtUtil::isFrontElementSel(basep)) basep = VN_AS(basep, NodeSel)->fromp();
                std::string name;
                if (const AstVarRef* const refp = VN_CAST(basep, VarRef)) {
                    name = SmtUtil::sizeVarName(m_varNames, refp->varp());
                } else if (const AstMemberRef* const memberp = VN_CAST(basep, MemberRef)) {
                    name = SmtUtil::sizeVarName(m_varNames, memberp);
                }
                if (!name.empty()) m_reducedSizes.insert(name);
            }

            // For 'with' clause: check array size limit and item.index support
            if (withp) {
                if (AstUnpackArrayDType* const adtypep
                    = VN_CAST(nodep->fromp()->dtypep()->skipRefp(), UnpackArrayDType)) {
                    const int arraySize = adtypep->elementsConst();
                    if (arraySize > v3Global.opt.constraintArrayLimit()) {
                        nodep->v3warn(CONSTRAINTIGN,
                                      "Constraint array reduction ignored (array size "
                                          + cvtToStr(arraySize)
                                          + " exceeds --constraint-array-limit of "
                                          + cvtToStr(v3Global.opt.constraintArrayLimit())
                                          + "), treating as state");
                        nodep->user1(false);
                        if (editFormat(nodep)) return;
                        nodep->v3fatalSrc("Method not handled in constraints? " << nodep);
                        return;
                    }
                }
            }

            // For without 'with' clause: need random array for variable registration
            const bool hasRandomArray = nodep->fromp()->user1();
            if (!withp && !hasRandomArray) {
                // No 'with' clause and not a random array - can't handle
                nodep->v3warn(CONSTRAINTIGN,
                              "Unsupported: randomizing this expression, treating as state");
                nodep->user1(false);
                if (editFormat(nodep)) return;
                nodep->v3fatalSrc("Method not handled in constraints? " << nodep);
                return;
            }
            const bool indexedRow = SmtUtil::isFrontElementSel(nodep->fromp())
                                    && !VN_AS(nodep->fromp(), NodeSel)->bitp()->user1();
            if (!VN_IS(nodep->fromp(), VarRef) && !VN_IS(nodep->fromp(), MemberRef)
                && !indexedRow) {
                // Non-dynamic subarrays and member arrays are handled in other parts of code
                nodep->v3warn(CONSTRAINTIGN, "Unsupported: Array reduction constraint on dynamic "
                                             "array inside array or struct");
                return;
            }

            // Create loop variable and header
            AstVar* const loopVarp
                = new AstVar{fl, VVarType::BLOCKTEMP, "__Vreduce", nodep->findIntDType()};
            AstForeachHeader* const headerp
                = new AstForeachHeader{fl, nodep->fromp()->cloneTreePure(false), loopVarp};

            const int width = nodep->width();
            const std::string zero = "#b" + std::string(width, '0');
            const char* smtOp;
            std::string seed = zero;
            switch (nodep->method()) {
            case VCMethod::ARRAY_R_PRODUCT:
                smtOp = "bvmul";
                seed.back() = '1';
                break;
            case VCMethod::ARRAY_R_AND:
                smtOp = "bvand";
                seed = "#b" + std::string(width, '1');
                break;
            case VCMethod::ARRAY_R_SUM: smtOp = "bvadd"; break;
            case VCMethod::ARRAY_R_OR: smtOp = "bvor"; break;
            default: smtOp = "bvxor"; break;
            }

            // Build loop body based on whether we have a 'with' clause
            AstVar* const textVarp = newTextVarp(nodep);
            AstNodeStmt* bodyp;
            if (withp) {
                // With 'with' clause: evaluate expression for each element
                const bool randArr = nodep->fromp()->user1();
                AstNodeExpr* const idxRefp = new AstVarRef{fl, loopVarp, VAccess::READ};
                AstNodeExpr* const elemSelp = newSel(fl, nodep->fromp()->unlinkFrBack(), idxRefp);
                elemSelp->user1(randArr);

                const auto elementArgp = [&](AstLambdaArgRef* refp) -> AstNodeExpr* {
                    if (!refp->index()) return elemSelp->cloneTreePure(false);
                    // The iterator position keeps its own width in a Boolean reduction.
                    AstVarRef* const idxp = new AstVarRef{fl, loopVarp, VAccess::READ};
                    return adjustWidth(fl, idxp, refp->width(), refp->dtypep()->numeric());
                };
                AstNode* perElemExprp = withp->exprp()->cloneTreePure(false);
                if (AstLambdaArgRef* const rootRefp = VN_CAST(perElemExprp, LambdaArgRef)) {
                    perElemExprp = elementArgp(rootRefp);
                    VL_DO_DANGLING(rootRefp->deleteTree(), rootRefp);
                } else {
                    perElemExprp->foreach([&](AstLambdaArgRef* refp) {
                        // This clone has no enclosing with. References bound inside the
                        // clone (including declarations) belong to a nested iterator.
                        const AstLambdaArgRef* const declp
                            = refp->index() ? withp->indexArgRefp() : withp->valueArgRefp();
                        if (refp->name() != declp->name() || V3Randomize::lambdaScopep(refp)) {
                            return;
                        }
                        if (!refp->index() && randArr) {
                            // Only ancestors of this random element become solver-dependent.
                            for (AstNode* parentp = refp->aboveLoopp(); parentp;
                                 parentp = parentp->aboveLoopp()) {
                                parentp->user1(true);
                            }
                        }
                        refp->replaceWith(elementArgp(refp));
                        VL_DO_DANGLING(pushDeletep(refp), refp);
                    });
                }
                VL_DO_DANGLING(elemSelp->deleteTree(), elemSelp);

                // Resolve enum literals in the cloned expression. General constant folding
                // can replace a solver-dependent operation with a fresh, unmarked node.
                if (VN_IS(perElemExprp, EnumItemRef)) {
                    perElemExprp = V3Const::constifyEdit(perElemExprp);
                } else {
                    // Folding replaces the reference. Finish walking the tree first.
                    std::vector<AstEnumItemRef*> refs;
                    perElemExprp->foreach([&](AstEnumItemRef* refp) { refs.push_back(refp); });
                    for (AstEnumItemRef* const refp : refs) V3Const::constifyEdit(refp);
                }

                bodyp = newTermAppendp(fl, textVarp,
                                       VN_AS(iterateSubtreeReturnEdits(perElemExprp), NodeExpr));
            } else {
                // Lower each term as an indexed access so the ordinary constraint visitor
                // registers the array under the correct object path and honors rand_mode.
                AstNodeExpr* const selp = newSel(fl, nodep->fromp()->unlinkFrBack(),
                                                 new AstVarRef{fl, loopVarp, VAccess::READ});
                selp->user1(true);
                bodyp = newTermAppendp(fl, textVarp,
                                       VN_AS(iterateSubtreeReturnEdits(selp), NodeExpr));
            }

            // The HDL array methods return zero for an empty container. Seed the operator
            // only when there are terms, so a singleton also has a valid binary expression.
            AstForeach* const foreachp = new AstForeach{fl, headerp, bodyp};
            nodep->replaceWith(newTextBuildp(fl, textVarp, "", foreachp,
                                             newTextApplyp(fl, textVarp, smtOp, zero, seed)));
            VL_DO_DANGLING(nodep->deleteTree(), nodep);
            return;
        }

        // We've handled DYN_SIZE already if they should be randomized
        if (nodep->method() == VCMethod::DYN_SIZE || nodep->method() == VCMethod::ASSOC_SIZE) {
            AstNodeExpr* nodeExprp = nodep->fromp();
            // Check if it is a pure chain of MemberRef ended with VarRef
            // if not throw warning
            while (VN_IS(nodeExprp, MemberRef)) {
                nodeExprp = VN_AS(nodeExprp, MemberRef)->fromp();
            }
            if (VN_IS(nodeExprp, VarRef)) {
                nodep->replaceWith(getConstFormat(nodep->cloneTreePure(false)));
                VL_DO_DANGLING(nodep->deleteTree(), nodep);
                return;
            }
        }

        nodep->v3warn(CONSTRAINTIGN,
                      "Unsupported: randomizing this expression, treating as state");
        nodep->user1(false);

        if (editFormat(nodep)) return;
        nodep->v3fatalSrc("Method not handled in constraints? " << nodep);
    }
    void visit(AstNodeFTaskRef* nodep) override {
        if (editFormat(nodep)) return;

        AstFunc* const funcp = VN_CAST(nodep->taskp(), Func);
        if (!funcp) {
            // Tasks have no return value and can't appear in expressions.
            // Parser rejects this, so reaching here indicates a compiler bug.
            nodep->v3fatalSrc("Unexpected task call in constraint expression");
            return;
        }

        AstNodeExpr* inlinedp = extractReturnExpr(funcp);
        if (!inlinedp) {
            nodep->v3warn(CONSTRAINTIGN,
                          "Unsupported: complex function in constraint, treating as state");
            nodep->user1(false);
            if (editFormat(nodep)) return;
            return;
        }

        // Map formal parameters to actual arguments using V3Task infrastructure
        const V3TaskConnects tconnects
            = V3Task::taskConnects(nodep, funcp->declsp(), nullptr, false);

        // Preserve the actual arguments separately from the inlined return expression.
        // Even an unused argument establishes ordering (IEEE 1800-2023 18.5.11).
        bool hasInput = false;
        std::map<const AstVar*, AstVar*> evaluated;
        AstBegin* setupp = nullptr;
        for (const auto& connection : tconnects) {
            AstArg* const argp = connection.second;
            if (!argp || !argp->exprp() || !argp->exprp()->user1()) continue;
            hasInput = true;
            if (!m_orderp) continue;
            VL_RESTORER(m_callDepth);
            ++m_callDepth;
            bool keep = false;
            {
                VL_RESTORER(m_keepArgumentp);
                m_keepArgumentp = &keep;
                AstNodeExpr* const readp
                    = VN_AS(iterateSubtreeReturnEdits(argp->exprp()->cloneTree(false)), NodeExpr);
                if (keep) {
                    // Evaluate a selected operand once, where its index is in scope. The
                    // same term supplies the function result and captures its solver name.
                    FileLine* const fl = argp->fileline();
                    if (!setupp) setupp = new AstBegin{fl, "", nullptr, true};
                    AstVar* const temp
                        = new AstVar{fl, VVarType::BLOCKTEMP, m_uniqueNames.get("__VargTerm"),
                                     nodep->findStringDType()};
                    temp->lifetime(VLifetime::AUTOMATIC_EXPLICIT);
                    setupp->addDeclsp(temp);
                    setupp->addStmtsp(
                        new AstAssign{fl, new AstVarRef{fl, temp, VAccess::WRITE}, readp});
                    evaluated.emplace(connection.first, temp);
                } else {
                    VL_DO_DANGLING(pushDeletep(readp), readp);
                }
            }
            if (keep && m_keepArgumentp) *m_keepArgumentp = true;
        }

        // A nonargument property is state of the called receiver. Preserve that receiver
        // before substituting the caller's expressions for the function inputs.
        AstMethodCall* const methodp = VN_CAST(nodep, MethodCall);
        const AstIfaceRefDType* const ifacep
            = methodp ? VN_CAST(methodp->fromp()->dtypep()->skipRefp(), IfaceRefDType) : nullptr;
        AstArg* const holderp = new AstArg{nodep->fileline(), "", inlinedp};
        inlinedp->foreach([&](AstVarRef* refp) {
            AstVar* const varp = refp->varp();
            if (varp->isFuncLocal() || (varp->isIO() && VN_IS(varp->aboveLoopp(), NodeFTask)))
                return;
            AstNodeModule* const ownerp = VN_CAST(varp->user2p(), NodeModule);
            // The body of a module function can read state through the same instance
            // handle that selects the callee. Bind it before substituting the actuals.
            const bool moduleState = VN_IS(ownerp, Module) || VN_IS(ownerp, Iface);
            if (methodp
                && ((ifacep && ifacep->ifacep() == ownerp && moduleState)
                    || (varp->isClassMember() && !varp->lifetime().isStatic()))) {
                refp->replaceWith(new AstMemberRef{refp->fileline(),
                                                   methodp->fromp()->cloneTreePure(false), varp});
                VL_DO_DANGLING(pushDeletep(refp), refp);
            } else if (moduleState) {
                refp->classOrPackagep(ownerp);
            }
        });
        inlinedp = holderp->exprp()->unlinkFrBack();
        VL_DO_DANGLING(holderp->deleteTree(), holderp);
        VL_RESTORER_COPY(m_argumentValues);
        for (const auto& entry : evaluated) m_argumentValues[entry.first] = entry.second;
        inlinedp->foreach([](AstNodeExpr* exprp) { exprp->user1(false); });

        // Substitute params with args in the return expression.
        // Track the root via a local pointer: when the root itself is a VarRef to a port
        // (e.g. body `F = d;`), the cloned root has no back pointer, so foreach's
        // replaceWith would trip the "no back" assertion -- substitute the root pointer
        // directly instead.
        for (const auto& tconnect : tconnects) {
            const AstVar* const portp = tconnect.first;
            AstArg* const argp = tconnect.second;
            if (!argp || !argp->exprp() || evaluated.count(portp)) continue;
            if (AstVarRef* const rootRefp = VN_CAST(inlinedp, VarRef)) {
                if (rootRefp->varp() == portp) {
                    inlinedp = argp->exprp()->cloneTreePure(false);
                    VL_DO_DANGLING(rootRefp->deleteTree(), rootRefp);
                    continue;
                }
            }
            inlinedp->foreach([&](AstVarRef* refp) {
                if (refp->varp() == portp) {
                    refp->replaceWith(argp->exprp()->cloneTreePure(false));
                    VL_DO_DANGLING(refp->deleteTree(), refp);
                }
            });
        }

        inlinedp->dtypep(nodep->dtypep());
        propagateUser1InlineRecurse(inlinedp);
        if (!hasInput) {
            nodep->replaceWith(inlinedp);
            VL_DO_DANGLING(pushDeletep(nodep), nodep);
            iterate(inlinedp);
            return;
        }
        FileLine* const fl = nodep->fileline();
        AstCExpr* const termp = new AstCExpr{fl};
        termp->dtypep(nodep->findStringDType());
        termp->add(
            new AstVarRef{fl, VN_AS(m_genp->user2p(), NodeModule), m_genp, VAccess::READWRITE});
        termp->add(".functionTerm(");
        {
            // The arguments have been visited at their source nesting depth. Substituted
            // copies in the return expression compute its value, not additional order edges.
            VL_RESTORER(m_orderp);
            m_orderp = nullptr;
            VL_RESTORER(m_inFunctionBody);
            m_inFunctionBody = true;
            termp->add(VN_AS(iterateSubtreeReturnEdits(inlinedp), NodeExpr));
        }
        termp->add(", " + cvtToStr(nodep->width()) + ")");
        if (setupp) {
            nodep->replaceWith(new AstExprStmt{fl, setupp, termp});
        } else {
            nodep->replaceWith(termp);
        }
        VL_DO_DANGLING(pushDeletep(nodep), nodep);
    }
    // Statements among the items need no lowering: the hoisted conditional disable-softs, the
    // registrations of a foreach body, and those that earlier items were lowered to
    void visit(AstNodeStmt* nodep) override {}
    void visit(AstNodeExpr* nodep) override {
        if (editFormat(nodep)) return;
        nodep->v3fatalSrc(
            "Visit function missing? Constraint function missing for math node: " << nodep);
    }
    void visit(AstNode* nodep) override {
        nodep->v3fatalSrc(
            "Visit function missing? Constraint function missing for node: " << nodep);
    }

    AstNodeExpr* selectedRowOperand(AstNodeExpr* targetp) {
        const AstCMethodHard* const methodp = VN_CAST(targetp, CMethodHard);
        const bool extentOnly = methodp && methodp->method() == VCMethod::DYN_SIZE;
        if (extentOnly) targetp = methodp->fromp();
        AstNodeDType* const dtp = targetp->dtypep()->skipRefp();
        if (!VN_IS(dtp, QueueDType) && !VN_IS(dtp, DynArrayDType)) return nullptr;
        std::vector<AstNodeExpr*> indices;
        AstNodeExpr* basep = targetp;
        while (SmtUtil::isFrontElementSel(basep)) {
            AstNodeSel* const selp = VN_AS(basep, NodeSel);
            if (selp->bitp()->width() != 32) return nullptr;
            indices.push_back(selp->bitp());
            basep = selp->fromp();
        }
        if (indices.empty() || (!VN_IS(basep, VarRef) && !VN_IS(basep, MemberRef))) return nullptr;
        FileLine* const fl = targetp->fileline();
        AstCExpr* const callp = new AstCExpr{fl};
        callp->dtypeSetString();
        callp->add(
            new AstVarRef{fl, VN_AS(m_genp->user2p(), NodeModule), m_genp, VAccess::READWRITE});
        callp->add(".rowOperand(");
        callp->add(buildNamePrefix(fl, basep));
        callp->add(", {");
        for (auto it = indices.rbegin(); it != indices.rend(); ++it) {
            if (it != indices.rbegin()) callp->add(", ");
            callp->add(VN_AS(iterateSubtreeReturnEdits((*it)->cloneTreePure(false)), NodeExpr));
        }
        callp->add(extentOnly ? "}, true)" : "})");
        return callp;
    }
    // Build the runtime statement that calls RANDOMIZER_DISABLE_SOFT on the
    // variable referenced by the given AstConstraintExpr.  Parser enforces
    // constraint_primary operand (verilog.y, IEEE 1800-2023 18.5.13).
    AstNodeStmt* buildDisableSoftCallStmt(AstConstraintExpr* nodep) {
        FileLine* const fl = nodep->fileline();
        AstLogIf* const guardp = VN_CAST(nodep->exprp(), LogIf);
        AstNodeExpr* const targetp = guardp ? guardp->rhsp() : nodep->exprp();
        AstNodeDType* const dtypep = targetp->dtypep()->skipRefp();
        std::string sizeName;
        if (VN_IS(dtypep, DynArrayDType) || VN_IS(dtypep, QueueDType)) {
            if (const AstVarRef* const refp = VN_CAST(targetp, VarRef)) {
                sizeName = SmtUtil::sizeVarName(m_varNames, refp->varp());
            } else if (const AstMemberRef* const memberp = VN_CAST(targetp, MemberRef)) {
                sizeName = SmtUtil::sizeVarName(m_varNames, memberp);
            }
        }
        AstNodeExpr* namep = selectedRowOperand(targetp);
        if (!namep) {
            namep = VN_IS(targetp, CMethodHard) ? buildSolveBeforeNameExpr(fl, targetp)
                                                : buildNamePrefix(fl, targetp);
        }
        if (!namep) {
            nodep->v3warn(E_UNSUPPORTED, "Unsupported variable selection in disable soft");
            return new AstBegin{fl, "", nullptr, true};
        }
        AstVarRef* const refp = VN_CAST(targetp, VarRef);
        const bool directField
            = refp && refp->varp()->isClassMember() && refp->varp()->rand().isRandomizable();
        AstCMethodHard* const callp = new AstCMethodHard{
            fl, new AstVarRef{fl, VN_AS(m_genp->user2p(), NodeModule), m_genp, VAccess::READWRITE},
            directField ? VCMethod::RANDOMIZER_DISABLE_SOFT_FIELD
                        : VCMethod::RANDOMIZER_DISABLE_SOFT,
            namep};
        callp->addPinsp(new AstConst{fl, AstConst::String{}, sizeName});
        // A direct field may occur only through a handle in the earlier soft terms.
        // Keep its identity even when it has no solver variable of its own.
        if (directField) {
            AstVarRef* const fieldp = refp->cloneTree(false);
            fieldp->access(VAccess::READWRITE);
            callp->addPinsp(fieldp);
            const uint32_t width = SmtUtil::arrayElementDTypep(refp->dtypep())->width();
            callp->addPinsp(new AstConst{fl, width});
            callp->addPinsp(new AstConst{fl, refp->dtypep()->dimensions(false).second});
        }
        callp->dtypeSetVoid();
        if (guardp) return new AstIf{fl, guardp->lhsp()->unlinkFrBack(), callp->makeStmt()};
        return callp->makeStmt();
    }

public:
    // CONSTRUCTORS
    explicit ConstraintExprVisitor(
        const RandomizeVarNames& varNames, bool needOrder,
        const std::set<const AstFunc*>& hiddenFunctions, const std::set<AstVar*>& guardedSizeVars,
        AstClass* classp, VMemberMap& memberMap, AstNode* nodep, AstBegin* inlineInitp,
        AstVar* genp, AstVar* randModeVarp, std::set<std::string>& writtenVars,
        uint32_t* uniqueConstraintIdp, V3UniqueNames& uniqueNames,
        AstNodeFTask* memberrefInitTaskp = nullptr,
        VInsertionSet<AstVar*>* sizeConstrainedArraysp = nullptr,
        AstNodeFTask* prepareConstrainedArraysp = nullptr,
        AstNodeFTask* constrSetupTaskp = nullptr, std::vector<AstNode*>* nativeBlocksp = nullptr,
        AstVar* receiverListp = nullptr, AstVar* receiverSlotp = nullptr)
        : m_varNames{varNames}
        , m_receiverListp{receiverListp}
        , m_receiverSlotp{receiverSlotp}
        , m_needOrder{needOrder}
        , m_hiddenFunctions{hiddenFunctions}
        , m_guardedSizeVars{guardedSizeVars}
        , m_classp{classp}
        , m_inlineInitBlockp{inlineInitp}
        , m_memberrefInitTaskp{memberrefInitTaskp}
        , m_constrSetupTaskp{constrSetupTaskp}
        , m_nativeBlocksp{nativeBlocksp}
        , m_genp{genp}
        , m_randModeVarp{randModeVarp}
        , m_memberMap{memberMap}
        , m_writtenVars{writtenVars}
        , m_sizeConstrainedArraysp{sizeConstrainedArraysp}
        , m_prepareConstrainedArraysp{prepareConstrainedArraysp}
        , m_uniqueConstraintIdp{uniqueConstraintIdp}
        , m_uniqueNames{uniqueNames} {
        if (m_receiverListp) {
            for (AstNode* itemp = nodep; itemp; itemp = itemp->nextp()) {
                itemp->foreach(
                    [&](AstMemberRef* fieldp) { m_receiverFields.insert(fieldp->varp()); });
            }
        }
        // Pre-pass before SMT lowering: extract conditional disable-soft
        // directives as runtime AstIf statements and append them to the
        // constraint-items chain so they reach the setup task body.  The SMT
        // visitor skips these via visit(AstNodeStmt) above.
        iterateAndNextNull(nodep);
    }
};

//######################################################################
// SMT-LIB solver back-end

class SolverSmtLowering final : public V3SolverLowering {
    // STATE
    const bool m_needOrder;
    std::set<const AstFunc*> m_hiddenFunctions;  // Functions redeclared in derived classes
    std::unordered_set<const AstNodeStmt*> m_inheritedRegistrations;  // Copied from base methods
    int m_distNum = 0;  // Dist bucket variable counter within a class for var naming
    std::set<std::string> m_writtenVars;  // Track write_var calls per class to avoid duplicates
    std::map<AstClass*, VInsertionSet<AstVar*>> m_sizeConstrainedArrays;  // Per-class arrays
    // For direct arrays the element table needs an explicit refresh after resize.
    // Nested arrays are re-registered when their owner's constraint setup runs.
    struct RowArrays final {
        std::map<std::string, AstVar*> storage;
        size_t depth;
        RowArrays()
            : depth{0} {}
        bool empty() const { return storage.empty(); }
    };
    std::map<AstClass*, RowArrays> m_rowArrays;
    std::set<AstVar*> m_guardedSizeVars;  // Size proxies with conditional source uses
    std::map<AstClass*, VInsertionSet<AstVar*>> m_resizedArrays;  // Resized by class constraints
    // A nested array's size belongs to the object being solved. Keep its receiver for
    // the resize and rand_mode checks; two members of the same class can have different sizes.
    std::map<AstVar*, AstMemberRef*> m_nestedSizeTargets;
    std::map<AstConstraint*, std::set<AstVar*>> m_constraintResizes;
    uint32_t m_uniqueConstraintId = 0;  // current ID of unique call

    // METHODS
    AstVar* getStaticRandModeVar(AstClass* const classp) {
        return m_modeVars.staticRandModeVarp(classp);
    }
    // Expand unique{a,b,c} with explicit elements into pairwise != constraints.
    // Whole-array unique{arr} is left for ConstraintExprVisitor's rand_unique handling.
    // Recurses into conditional and foreach bodies, so that the pairwise
    // constraints stay under the guard they were written under.
    static void expandUniqueElementList(AstNode* itemsp) {
        for (AstNode* const itemp : VNList<AstNode>{itemsp}) {
            if (const AstConstraintIf* const ifp = VN_CAST(itemp, ConstraintIf)) {
                expandUniqueElementList(ifp->thensp());
                expandUniqueElementList(ifp->elsesp());
                continue;
            }
            if (const AstConstraintForeach* const foreachp = VN_CAST(itemp, ConstraintForeach)) {
                expandUniqueElementList(foreachp->bodyp());
                continue;
            }
            AstConstraintUnique* const uniquep = VN_CAST(itemp, ConstraintUnique);
            if (!uniquep) continue;

            std::vector<AstNodeExpr*> exprItems;
            bool hasArrayVarRef = false;
            for (AstNodeExpr* const rp : uniquep->rangespList()) {
                if (const AstVarRef* const vrp = VN_CAST(rp, VarRef)) {
                    // A container's elements are made distinct by rand_unique, not pairwise
                    const AstNodeDType* const dtypep = vrp->varp()->dtypep()->skipRefp();
                    if (VN_IS(dtypep, NodeArrayDType) || VN_IS(dtypep, QueueDType)
                        || VN_IS(dtypep, DynArrayDType) || VN_IS(dtypep, AssocArrayDType)
                        || VN_IS(dtypep, WildcardArrayDType)) {
                        hasArrayVarRef = true;
                        continue;
                    }
                }
                exprItems.push_back(rp);
            }

            if (exprItems.size() >= 2) {
                FileLine* const fl = uniquep->fileline();
                for (size_t i = 0; i < exprItems.size(); i++) {
                    for (size_t j = i + 1; j < exprItems.size(); j++) {
                        AstNodeExpr* const lhsp = exprItems[i]->cloneTree(false);
                        AstNodeExpr* const rhsp = exprItems[j]->cloneTree(false);
                        AstNeq* const neqp = new AstNeq{fl, lhsp, rhsp};
                        neqp->user1(true);
                        AstConstraintExpr* const cexprp = new AstConstraintExpr{fl, neqp};
                        uniquep->addNextHere(cexprp);
                    }
                }
                if (!hasArrayVarRef) {
                    uniquep->unlinkFrBack();
                    VL_DO_DANGLING(uniquep->deleteTree(), uniquep);
                }
            } else if (exprItems.size() == 1 && !hasArrayVarRef) {
                // A set of one element is unique whatever that element holds
                uniquep->unlinkFrBack();
                VL_DO_DANGLING(uniquep->deleteTree(), uniquep);
            }
        }
    }
    void createRandomGenerator(AstClass* const classp) {
        if (classp->user3p()) return;
        if (classp->extendsp()) {
            createRandomGenerator(classp->extendsp()->classp());
            return;
        }
        AstVar* const genp = new AstVar{classp->fileline(), VVarType::MEMBER, "constraint",
                                        classp->findBasicDType(VBasicDTypeKwd::RANDOM_GENERATOR)};
        genp->user2p(classp);
        classp->addMembersp(genp);
        classp->user3p(genp);
    }
    AstTask* createPrepareConstrainedArraysTask(AstClass* const classp) {
        static const char* const name = "__Vprepare_constrained_arrays";
        AstTask* const taskp = new AstTask{classp->fileline(), name};
        taskp->classMethod(true);
        classp->addMembersp(taskp);
        m_memberMap.insert(classp, taskp);
        return taskp;
    }
    AstTask* getCreateAggrResizeTask(AstClass* const classp) {
        static constexpr const char* const name = "__Vresize_constrained_arrays";
        AstTask* resizeTaskp = VN_AS(m_memberMap.findMember(classp, name), Task);
        if (resizeTaskp) return resizeTaskp;
        resizeTaskp = new AstTask{classp->fileline(), name};
        resizeTaskp->classMethod(true);
        resizeTaskp->isVirtual(true);
        classp->addMembersp(resizeTaskp);
        m_memberMap.insert(classp, resizeTaskp);
        return resizeTaskp;
    }
    static void addSetRandMode(AstNodeFTask* const ftaskp, AstVar* const genp,
                               AstVar* const randModeVarp) {
        FileLine* const fl = ftaskp->fileline();
        AstCMethodHard* const setRandModep = new AstCMethodHard{
            fl, new AstVarRef{fl, VN_AS(genp->user2p(), NodeModule), genp, VAccess::WRITE},
            VCMethod::CLASS_SET_RANDMODE,
            new AstVarRef{fl, VN_AS(randModeVarp->user2p(), NodeModule), randModeVarp,
                          VAccess::READ}};
        setRandModep->dtypeSetVoid();
        ftaskp->addStmtsp(setRandModep->makeStmt());
    }
    static void addSetStaticRandMode(AstNodeFTask* const ftaskp, AstVar* const genp,
                                     AstVar* const staticRandModeVarp) {
        FileLine* const fl = ftaskp->fileline();
        AstCMethodHard* const setp = new AstCMethodHard{
            fl, new AstVarRef{fl, VN_AS(genp->user2p(), NodeModule), genp, VAccess::WRITE},
            VCMethod::RANDOMIZER_SET_STATIC_RANDMODE,
            new AstVarRef{fl, VN_AS(staticRandModeVarp->user2p(), NodeModule), staticRandModeVarp,
                          VAccess::READ}};
        setp->dtypeSetVoid();
        ftaskp->addStmtsp(setp->makeStmt());
    }
    AstTask* newSetupConstraintTask(AstClass* const nodep, const std::string& name) {
        AstTask* const taskp = new AstTask{nodep->fileline(), name + "_setup_constraint"};
        taskp->classMethod(true);
        nodep->addMembersp(taskp);
        return taskp;
    }
    AstTask* newResizeConstrainedArrayTask(AstClass* const nodep, const std::string& name) {
        AstTask* const taskp = new AstTask{nodep->fileline(), name + "_resize_constrained_array"};
        taskp->classMethod(true);
        nodep->addMembersp(taskp);
        return taskp;
    }
    AstNodeStmt* implementConstraintsClear(FileLine* const fileline, AstVar* const genp) {
        AstCMethodHard* const clearp = new AstCMethodHard{
            fileline,
            new AstVarRef{fileline, VN_AS(genp->user2p(), NodeModule), genp, VAccess::READWRITE},
            VCMethod::RANDOMIZER_CLEARCONSTRAINTS};
        clearp->dtypeSetVoid();
        return clearp->makeStmt();
    }
    AstNodeStmt* implementConstraintsClearAll(FileLine* const fileline, AstVar* const genp) {
        AstCMethodHard* const clearp = new AstCMethodHard{
            fileline,
            new AstVarRef{fileline, VN_AS(genp->user2p(), NodeModule), genp, VAccess::READWRITE},
            VCMethod::RANDOMIZER_CLEARALL};
        clearp->dtypeSetVoid();
        return clearp->makeStmt();
    }
    // Get or create a size variable for a constrained dynamic/queue/assoc array.
    // Returns the size variable. Sets wasCreated=true if a new variable was made.
    AstVar* createOrGetSizeVar(AstVar* const arrVarp, FileLine* const fl,
                               AstNodeDType* const signed32DTypep, bool& wasCreated) {
        AstVar* sizeVarp = VN_CAST(arrVarp->user4p(), Var);
        wasCreated = false;
        if (!sizeVarp) {
            AstClass* const classp = VN_AS(arrVarp->user2p(), Class);
            sizeVarp
                = new AstVar{fl, VVarType::MEMBER,
                             SmtUtil::sizeVarName(m_modeVars.varNames, arrVarp), signed32DTypep};
            classp->addMembersp(sizeVarp);
            m_memberMap.insert(classp, sizeVarp);
            sizeVarp->user2p(classp);
            arrVarp->user4p(sizeVarp);
            wasCreated = true;
        }
        return sizeVarp;
    }
    // The class constraint may refer to a different object through a chain of rand handles.
    AstVar* nestedSizeVar(AstClass* classp, AstMemberRef* memberp, bool& wasCreated) {
        const std::string name = SmtUtil::sizeVarName(m_modeVars.varNames, memberp);
        if (name.empty()) return nullptr;
        for (AstClass* cp = classp; cp; cp = cp->extendsp() ? cp->extendsp()->classp() : nullptr) {
            if (AstNode* const foundp = m_memberMap.findMember(cp, name))
                return VN_AS(foundp, Var);
        }
        AstVar* const sizep
            = new AstVar{memberp->fileline(), VVarType::MEMBER, name, memberp->findIntDType()};
        classp->addMembersp(sizep);
        m_memberMap.insert(classp, sizep);
        sizep->user2p(classp);
        AstMemberRef* const targetp = memberp->cloneTree(false);
        m_nestedSizeTargets.emplace(sizep, targetp);
        pushDeletep(targetp);
        wasCreated = true;
        return sizep;
    }
    void recordRowArray(RowArrays& rows, AstNodeExpr* basep, size_t depth = 1) {
        rows.depth = std::max(rows.depth, depth);
        if (AstNodeExpr* const rootp = SmtUtil::indexedFieldRootp(basep)) basep = rootp;
        if (const AstVarRef* const refp = VN_CAST(basep, VarRef)) {
            rows.storage.emplace(SmtUtil::sizeVarName(m_modeVars.varNames, refp->varp()),
                                 refp->varp());
        } else {
            rows.storage.emplace(
                SmtUtil::sizeVarName(m_modeVars.varNames, VN_AS(basep, MemberRef)), nullptr);
        }
    }
    static void addDirectRowArrays(VInsertionSet<AstVar*>& arrays, const RowArrays& rows) {
        for (const auto& entry : rows.storage) {
            if (entry.second) arrays.insert(entry.second);
        }
    }
    // A snapshot or a previous resize can replace storage beneath an unchanged root.
    // Re-register the live elements before the first size solve accesses any arrays.
    void refreshRowInputs(FileLine* fl, const RowArrays& rows, AstFunc* funcp, AstVar* genp) {
        for (const auto& entry : rows.storage) {
            if (entry.second) funcp->addStmtsp(newArrayElemRefresh(fl, entry.second, genp));
        }
    }
    AstVar* phaseSizeVar(AstVar* keyp) const {
        return m_nestedSizeTargets.count(keyp) ? keyp : VN_AS(keyp->user4p(), Var);
    }
    static bool hasSizeGuard(AstNode* sitep) {
        for (AstNode* p = sitep->aboveLoopp(); p; p = p->aboveLoopp()) {
            if (VN_IS(p, ConstraintIf) || VN_IS(p, LogIf) || VN_IS(p, Cond)) return true;
            if (VN_IS(p, Constraint) || VN_IS(p, Begin)) break;
        }
        return false;
    }
    static AstVarRef* newSizeRef(FileLine* fl, AstVar* sizep, bool sourceUse = false) {
        AstVarRef* const refp
            = new AstVarRef{fl, VN_AS(sizep->user2p(), NodeModule), sizep, VAccess::READ};
        refp->user1(true);
        refp->user4(sourceUse);
        return refp;
    }
    static AstConstraintExpr* sizeDomainConstraint(FileLine* fl, AstVar* sizep,
                                                   AstNodeDType* arrayDTypep) {
        const AstQueueDType* const queuep = VN_CAST(arrayDTypep->skipRefp(), QueueDType);
        AstNodeExpr* boundp;
        if (queuep && queuep->boundp()
            && queuep->boundConst() < std::numeric_limits<int32_t>::max()) {
            // An unsigned comparison also excludes every negative signed size.
            const uint32_t capacity = static_cast<uint32_t>(queuep->boundConst()) + 1;
            boundp = new AstLte{fl, newSizeRef(fl, sizep), new AstConst{fl, capacity}};
        } else {
            boundp = new AstGteS{fl, newSizeRef(fl, sizep), new AstConst{fl, 0}};
        }
        boundp->user1(true);
        return new AstConstraintExpr{fl, boundp};
    }
    static void addUpdateRandVarsStmts(AstFunc* const updatep, AstNode* const stmtsp) {
        for (AstNode* const stmtp : VNList<AstNode>{stmtsp}) {
            if (AstBegin* const blockp = VN_CAST(stmtp, Begin)) {
                addUpdateRandVarsStmts(updatep, blockp->stmtsp());
                continue;
            }
            AstStmtExpr* const stmtExprp = VN_CAST(stmtp, StmtExpr);
            if (!stmtExprp) continue;
            AstCMethodHard* const methodp = VN_CAST(stmtExprp->exprp(), CMethodHard);
            if (methodp && methodp->method() == VCMethod::RANDOMIZER_MARK_MEMBER_RANDC) {
                // A static member has the same history before and after the copy.
                AstNodeVarRef* const historyp = VN_CAST(methodp->pinsp()->nextp(), NodeVarRef);
                if (historyp && historyp->varp()->lifetime().isStatic()) continue;
                // The value and its copied cycle now belong to the clone.
                updatep->addStmtsp(stmtExprp->cloneTree(false));
                continue;
            }
            if (!methodp || methodp->method() != VCMethod::RANDOMIZER_WRITE_VAR) continue;

            AstNodeVarRef* const varRefp = VN_AS(methodp->pinsp(), NodeVarRef);
            if (varRefp->varp()->lifetime().isStatic()) {
                // There is no need to update pointer to a static variable
                continue;
            }
            AstCMethodHard* const updateMethodp = new AstCMethodHard{
                methodp->fileline(), methodp->fromp()->cloneTreePure(false),
                VCMethod::RANDOMIZER_UPDATE_VAR, varRefp->cloneTreePure(false)};
            updateMethodp->dtypeSetVoid();
            AstNodeExpr* const namep = VN_AS(varRefp->nextp()->nextp(), NodeExpr);
            updateMethodp->addPinsp(namep->cloneTreePure(false));
            updateMethodp->method(VCMethod::RANDOMIZER_UPDATE_VAR);
            updatep->addStmtsp(updateMethodp->makeStmt());
        }
    }

    void addUpdateRandVarsBody(AstClass* const nodep, AstFunc* const randomizep) {
        UASSERT_OBJ(!nodep->hasRandVarsUpdate(), nodep, "__VupdateRandVars already exists");
        AstFunc* const updatep = new AstFunc{nodep->fileline(), "__VupdateRandVars"};
        updatep->classMethod(true);
        updatep->isVirtual(true);
        updatep->keepAlive(true);
        updatep->needsSyms(false);
        nodep->addMembersp(updatep);
        nodep->hasRandVarsUpdate(true);

        for (AstClass* classp = nodep; classp;
             classp = classp->extendsp() ? classp->extendsp()->classp() : nullptr) {
            AstNodeFTask* const newp = VN_AS(m_memberMap.findMember(classp, "new"), NodeFTask);
            addUpdateRandVarsStmts(updatep, newp->stmtsp());
        }
    }

    // Rewrite a LogIf-of-Dist chain into nested AstConstraintIf. The outermost
    // AstLogIf shell is left for the caller's AstConstraintExpr to free; inner
    // shells are deleted here once their children are transplanted.
    AstConstraintIf* liftLogIfChainToConstraintIf(AstLogIf* logIfp) {
        FileLine* const fl = logIfp->fileline();
        AstNodeExpr* const condp = logIfp->lhsp()->unlinkFrBack();
        AstNodeExpr* const rhsp = logIfp->rhsp()->unlinkFrBack();
        AstNodeConstraintItem* thenBodyp;
        if (AstLogIf* const innerLogIfp = VN_CAST(rhsp, LogIf)) {
            thenBodyp = liftLogIfChainToConstraintIf(innerLogIfp);
            VL_DO_DANGLING(pushDeletep(innerLogIfp), innerLogIfp);
        } else {
            thenBodyp = new AstConstraintExpr{fl, rhsp};
        }
        return new AstConstraintIf{fl, condp, thenBodyp, nullptr};
    }

    static bool distBoundRefsRandVar(const AstNode* boundp) {
        return boundp->exists(
            [](const AstVarRef* vrefp) { return vrefp->varp()->rand().isRandomizable(); });
    }

    static bool distBoundRefsModeVar(const AstNode* boundp) {
        return boundp->exists([](const AstVarRef* vrefp) {
            if (!vrefp->varp()->rand().isRandomizable()) return false;
            const RandomizeMode rmode = {.asUQuad = vrefp->varp()->user1()};
            return rmode.usesMode;
        });
    }

    // Cloned operands retain their solve dependency. A non-rand field of a rand
    // object remains state in both membership tests and weighted selections.
    // (distExpr >= lo) && (distExpr <= hi); signed comparisons for signed vars
    static AstNodeExpr* newDistRangeMembership(AstDist* distp, const AstInsideRange* irp) {
        FileLine* const fl = distp->fileline();
        const bool isSigned = distp->exprp()->isSigned();
        AstNodeExpr* const distExprGtep = distp->exprp()->cloneTreePure(false);
        AstNodeExpr* const distExprLtep = distp->exprp()->cloneTreePure(false);
        AstNodeExpr* const gep
            = isSigned ? static_cast<AstNodeExpr*>(
                             new AstGteS{fl, distExprGtep, irp->lhsp()->cloneTreePure(false)})
                       : static_cast<AstNodeExpr*>(
                             new AstGte{fl, distExprGtep, irp->lhsp()->cloneTreePure(false)});
        AstNodeExpr* const lep
            = isSigned ? static_cast<AstNodeExpr*>(
                             new AstLteS{fl, distExprLtep, irp->rhsp()->cloneTreePure(false)})
                       : static_cast<AstNodeExpr*>(
                             new AstLte{fl, distExprLtep, irp->rhsp()->cloneTreePure(false)});
        gep->user1(true);
        lep->user1(true);
        AstNodeExpr* const andp = new AstLogAnd{fl, gep, lep};
        andp->user1(true);
        return andp;
    }

    struct DistBucket final {
        const AstDistItem* itemp;  // Original range and per-item weight
        AstNodeExpr* weightExprp;  // Weight of all values in this bucket
    };

    static AstNodeExpr* distResize(FileLine* flp, AstNodeExpr* exprp, int width) {
        if (exprp->width() < width) return new AstExtend{flp, exprp, width};
        if (exprp->width() > width) return new AstSel{flp, exprp, 0, width};
        return exprp;
    }

    // Subtract at the bounds' width, then widen before adding one. This also handles
    // signed ranges crossing zero and the full domain, whose cardinality needs an extra bit.
    static AstNodeExpr* newDistRangeSize(const AstInsideRange* irp, int width, bool sign,
                                         bool symbolic = false) {
        FileLine* const flp = irp->fileline();
        AstNodeExpr* const diffp = new AstSub{flp, irp->rhsp()->cloneTreePure(false),
                                              irp->lhsp()->cloneTreePure(false)};
        AstNodeExpr* const widep = distResize(flp, diffp, width);
        AstNodeExpr* const sizep
            = new AstAdd{flp, new AstConst{flp, AstConst::WidthedValue{}, width, 1}, widep};
        if (symbolic) {
            for (AstNodeExpr* const partp : {diffp, widep, sizep}) partp->user1(true);
        }
        // An unsigned range starting at zero or ending at the maximum cannot be empty.
        const AstConst* const lowConstp = VN_CAST(irp->lhsp(), Const);
        const AstConst* const highConstp = VN_CAST(irp->rhsp(), Const);
        if (!sign
            && ((lowConstp && lowConstp->isZero())
                || (highConstp && highConstp->num().isEqAllOnes())))
            return sizep;
        AstNodeExpr* const lowp = irp->lhsp()->cloneTreePure(false);
        AstNodeExpr* const highp = irp->rhsp()->cloneTreePure(false);
        AstNodeExpr* const validp = sign ? static_cast<AstNodeExpr*>(new AstLteS{flp, lowp, highp})
                                         : static_cast<AstNodeExpr*>(new AstLte{flp, lowp, highp});
        AstNodeExpr* const countp = new AstCond{
            flp, validp, sizep, new AstConst{flp, AstConst::WidthedValue{}, width, 0}};
        if (symbolic) {
            validp->user1(true);
            countp->user1(true);
        }
        return countp;
    }

    // Number of bits in the largest offset from the low end of the range.
    static int distRangeBits(const AstInsideRange* irp) {
        const int width = irp->lhsp()->width();
        const AstConst* const lop = VN_CAST(irp->lhsp(), Const);
        const AstConst* const hip = VN_CAST(irp->rhsp(), Const);
        if (!lop || !hip || lop->num().isFourState() || hip->num().isFourState()) return width;
        V3Number delta{irp->fileline(), width, 0};
        delta.opSub(hip->num(), lop->num());
        return delta.mostSetBitP1();
    }

    // The bucket draw must represent the sum of the weights, including every element
    // of a per-value (:=) range. Keep the usual 64-bit draw for small distributions.
    static int distWeightBits(const AstDist* distp) {
        unsigned count = 0;
        int maxBits = 1;
        for (const AstDistItem* const itemp : distp->itemspList()) {
            const AstConst* const weightp = VN_CAST(itemp->weightp(), Const);
            if (weightp && weightp->isZero()) continue;
            ++count;
            int bits = weightp ? static_cast<int>(weightp->num().mostSetBitP1())
                               : itemp->weightp()->width();
            if (!itemp->isWhole()) {
                if (const AstInsideRange* const irp = VN_CAST(itemp->rangep(), InsideRange)) {
                    bits += distRangeBits(irp);
                }
            }
            maxBits = std::max(maxBits, bits);
        }
        return maxBits + (count > 1 ? V3Number::log2b(count - 1) + 1 : 0);
    }

    // Keep at least a word of excess randomness when reducing modulo a wide bound,
    // just as $urandom_range uses a 64-bit draw for a 32-bit range.
    static AstNodeExpr* newDistDraw(AstNodeExpr* boundp, int boundBits, int resultWidth) {
        FileLine* const flp = boundp->fileline();
        if (boundBits > 32 && boundBits <= 64) {
            AstCExpr* const drawp = new AstCExpr{flp, "VL_RANDOM_BELOW_Q(", 64};
            drawp->add(distResize(flp, boundp, 64));
            drawp->add(")");
            return distResize(flp, drawp, resultWidth);
        }
        const int drawWidth = std::max(64, boundBits + 32);
        AstNodeExpr* const randp = new AstRand{flp, nullptr, false};
        randp->dtypeSetBitSized(drawWidth, VSigning::UNSIGNED);
        return distResize(flp, new AstModDiv{flp, randp, distResize(flp, boundp, drawWidth)},
                          resultWidth);
    }

    std::vector<DistBucket> collectDistBuckets(AstDist* const distp, int weightWidth) {
        FileLine* const fl = distp->fileline();
        std::vector<DistBucket> buckets;
        for (AstDistItem* const ditemp : distp->itemspList()) {
            const AstConst* const wp = VN_CAST(ditemp->weightp(), Const);
            if (wp && wp->isZero()) continue;
            AstNodeExpr* weightExprp
                = distResize(fl, ditemp->weightp()->cloneTreePure(false), weightWidth);
            if (!ditemp->isWhole()) {
                if (const AstInsideRange* const irp = VN_CAST(ditemp->rangep(), InsideRange)) {
                    weightExprp = new AstMul{
                        fl, weightExprp,
                        newDistRangeSize(irp, weightWidth, distp->exprp()->isSigned())};
                }
            }
            buckets.push_back({ditemp, weightExprp});
        }
        return buckets;
    }

    // Membership test for one bucket: a range comparison or an equality.
    static AstNodeExpr* newDistMembershipTerm(AstDist* distp, AstNodeExpr* rangep) {
        if (const AstInsideRange* const irp = VN_CAST(rangep, InsideRange)) {
            return newDistRangeMembership(distp, irp);
        }
        FileLine* const fl = distp->fileline();
        AstNodeExpr* const eqExprp = distp->exprp()->cloneTreePure(false);
        AstNodeExpr* const eqp = new AstEq{fl, eqExprp, rangep->cloneTreePure(false)};
        eqp->user1(true);
        return eqp;
    }

    // Hard constraint that the dist value stays inside the union of its ranges
    // (IEEE 1800-2023 18.5.3: values outside the set must never appear).
    AstNodeExpr* newDistMembership(AstDist* distp, bool soft) {
        FileLine* const fl = distp->fileline();
        AstNodeExpr* unionExprp = nullptr;
        for (AstDistItem* const itemp : distp->itemspList()) {
            AstNodeExpr* const weightp = itemp->weightp();
            const AstConst* const cp = VN_CAST(weightp, Const);
            // A zero-weight item cannot supply a value. In a source soft its operands still
            // identify the constraint for disable soft (IEEE 1800-2023 18.5.13.2).
            if (cp && cp->isZero() && !soft) continue;
            AstNodeExpr* memberp = newDistMembershipTerm(distp, itemp->rangep());
            if (!cp || cp->isZero()) {
                AstNeq* const nzp
                    = new AstNeq{fl, weightp->cloneTreePure(false),
                                 new AstConst{fl, AstConst::WidthedValue{}, weightp->width(), 0}};
                nzp->user1(weightp->user1());
                memberp = new AstLogAnd{fl, memberp, nzp};
                memberp->user1(true);
            }
            if (!unionExprp) {
                unionExprp = memberp;
            } else {
                unionExprp = new AstLogOr{fl, memberp, unionExprp};
                unionExprp->user1(true);
            }
        }
        return unionExprp ? unionExprp : new AstConst{fl, AstConst::BitFalse{}};
    }

    // Gate junction with constants folded and identical terms merged.
    AstNodeExpr* newGateJoin(FileLine* fl, AstNodeExpr* ap, AstNodeExpr* bp, bool isAnd) {
        if (ap->sameTree(bp)) {
            VL_DO_DANGLING(pushDeletep(bp), bp);
            return ap;
        }
        if (VN_IS(bp, Const)) std::swap(ap, bp);
        if (VN_IS(ap, Const)) {
            const bool constWins = VN_AS(ap, Const)->isZero() == isAnd;
            if (!constWins) std::swap(ap, bp);
            VL_DO_DANGLING(pushDeletep(bp), bp);
            return ap;
        }
        if (isAnd) return new AstLogAnd{fl, ap, bp};
        return new AstLogOr{fl, ap, bp};
    }
    AstNodeExpr* newGateOr(FileLine* fl, AstNodeExpr* ap, AstNodeExpr* bp) {
        return newGateJoin(fl, ap, bp, false);
    }
    AstNodeExpr* newGateAnd(FileLine* fl, AstNodeExpr* ap, AstNodeExpr* bp) {
        return newGateJoin(fl, ap, bp, true);
    }

    // The rand_mode bit of varp: static class var, owner object's array via the
    // member select, or this object's array.
    AstNodeExpr* newModeBitRead(AstVar* varp, const AstMemberRef* memberRefp, AstVar* randModeVarp,
                                FileLine* fl) {
        AstNodeExpr* arrayp = nullptr;
        if (varp->lifetime().isStatic()) {
            AstClass* const ownerp = VN_CAST(varp->user2p(), Class);
            UASSERT_OBJ(ownerp, varp, "usesMode static var without an owning class");
            AstVar* const smodep = getStaticRandModeVar(ownerp);
            UASSERT_OBJ(smodep, varp, "usesMode static var without a static rand-mode array");
            arrayp = new AstVarRef{fl, VN_AS(smodep->user2p(), NodeModule), smodep, VAccess::READ};
        } else if (memberRefp) {
            AstVar* const memberModep
                = RandModeVars::randModeVarp(VN_AS(varp->user2p(), NodeModule));
            UASSERT_OBJ(memberModep, varp, "usesMode member without a class rand-mode array");
            arrayp = new AstMemberRef{fl, memberRefp->fromp()->cloneTreePure(false), memberModep};
        } else {
            UASSERT_OBJ(randModeVarp, varp, "rand_mode variable without a class mode array");
            arrayp = new AstVarRef{fl, VN_AS(randModeVarp->user2p(), NodeModule), randModeVarp,
                                   VAccess::READ};
        }
        const RandomizeMode rmode = {.asUQuad = varp->user1()};
        AstDynArraySel* const atp = new AstDynArraySel{fl, arrayp, new AstConst{fl, rmode.index}};
        atp->dtypeSetUInt32();
        return atp;
    }

    // The rand_mode bit of one variable access, or a constant when it has none.
    // A non-rand value can never be re-drawn; a non-rand owner level is skipped.
    AstNodeExpr* newVarGate(AstVar* varp, const AstMemberRef* memberRefp, bool ownerLevel,
                            AstVar* randModeVarp, FileLine* fl) {
        if (varp->isStdRandomizeArg()) return new AstConst{fl, AstConst::BitTrue{}};
        if (!varp->rand().isRandomizable()) {
            return new AstConst{fl, AstConst::BitTrue{}, ownerLevel};
        }
        const RandomizeMode rmode = {.asUQuad = varp->user1()};
        if (!rmode.usesMode) return new AstConst{fl, AstConst::BitTrue{}};
        return newModeBitRead(varp, memberRefp, randModeVarp, fl);
    }

    // Change bit of one variable access, ANDed level by level down the
    // member-select owner path.
    AstNodeExpr* newAccessGate(const AstNode* nodep, bool ownerLevel, AstVar* randModeVarp,
                               FileLine* fl) {
        if (const AstMemberRef* const memberRefp = VN_CAST(nodep, MemberRef)) {
            return newGateAnd(
                fl, newVarGate(memberRefp->varp(), memberRefp, ownerLevel, randModeVarp, fl),
                newAccessGate(memberRefp->fromp(), true, randModeVarp, fl));
        }
        if (const AstNodeVarRef* const refp = VN_CAST(nodep, NodeVarRef)) {
            return newVarGate(refp->varp(), nullptr, ownerLevel, randModeVarp, fl);
        }
        if (const AstNodeSel* const selp = VN_CAST(nodep, NodeSel)) {
            return newAccessGate(selp->fromp(), true, randModeVarp, fl);
        }
        if (distBoundRefsModeVar(nodep)) {
            nodep->v3warn(E_UNSUPPORTED,
                          "Unsupported: 'rand_mode' on a variable used inside this form of"
                          " 'dist' expression");
        }
        return new AstConst{fl, AstConst::BitTrue{}};
    }

    // Gate of one dist expression node: nonzero while its value can still be
    // freshly drawn. Constant when no runtime rand_mode bit is involved.
    AstNodeExpr* newDistGate(const AstNode* nodep, AstVar* randModeVarp, FileLine* fl) {
        if (VN_IS(nodep, NodeVarRef) || VN_IS(nodep, MemberRef)) {
            return newAccessGate(nodep, false, randModeVarp, fl);
        }
        // A selection is drawn through its base; the index never gates.
        if (const AstNodeSel* const selp = VN_CAST(nodep, NodeSel)) {
            return newDistGate(selp->fromp(), randModeVarp, fl);
        }
        if (const AstSel* const selp = VN_CAST(nodep, Sel)) {
            return newDistGate(selp->fromp(), randModeVarp, fl);
        }
        if (const AstStructSel* const selp = VN_CAST(nodep, StructSel)) {
            return newDistGate(selp->fromp(), randModeVarp, fl);
        }
        if (const AstCMethodHard* const methodp = VN_CAST(nodep, CMethodHard)) {
            if (methodp->method() == VCMethod::DYN_SIZE) {
                return newDistGate(methodp->fromp(), randModeVarp, fl);
            }
        }
        // A conditional re-draws through an active selector or the selected arm.
        if (const AstCond* const condp = VN_CAST(nodep, Cond)) {
            AstNodeExpr* const thenGatep = newDistGate(condp->thenp(), randModeVarp, fl);
            AstNodeExpr* const elseGatep = newDistGate(condp->elsep(), randModeVarp, fl);
            AstNodeExpr* armGatep = thenGatep;
            if (thenGatep->sameTree(elseGatep)) {
                VL_DO_DANGLING(pushDeletep(elseGatep), elseGatep);
            } else {
                armGatep
                    = new AstCond{fl, condp->condp()->cloneTreePure(false), thenGatep, elseGatep};
            }
            return newGateOr(fl, newDistGate(condp->condp(), randModeVarp, fl), armGatep);
        }
        if (const AstNodeUniop* const uopp = VN_CAST(nodep, NodeUniop)) {
            return newDistGate(uopp->lhsp(), randModeVarp, fl);
        }
        if (const AstNodeBiop* const bopp = VN_CAST(nodep, NodeBiop)) {
            return newGateOr(fl, newDistGate(bopp->lhsp(), randModeVarp, fl),
                             newDistGate(bopp->rhsp(), randModeVarp, fl));
        }
        if (distBoundRefsModeVar(nodep)) {
            nodep->v3warn(E_UNSUPPORTED,
                          "Unsupported: 'rand_mode' on a variable used inside this form of"
                          " 'dist' expression");
        }
        // Constants and remaining forms re-draw only if a rand var is inside.
        return new AstConst{fl, AstConst::BitTrue{}, distBoundRefsRandVar(nodep)};
    }

    // Draw only when the dist value can change. Hard membership applies in either case.
    AstNodeConstraintItem* gateFrozenDist(AstNodeConstraintItem* chainp, AstDist* distp,
                                          AstVar* randModeVarp) {
        FileLine* const fl = distp->fileline();
        AstNodeExpr* gatep = newDistGate(distp->exprp(), randModeVarp, fl);
        if (VN_IS(gatep, Const)) {
            const bool drawable = !VN_AS(gatep, Const)->isZero();
            VL_DO_DANGLING(pushDeletep(gatep), gatep);
            if (drawable) return chainp;
            VL_DO_DANGLING(pushDeletep(chainp), chainp);
            return nullptr;
        }
        return new AstConstraintIf{fl, gatep, chainp, nullptr};
    }

    AstNodeExpr* newUniformRangePick(AstDist* distp, const AstInsideRange* irp) {
        FileLine* const fl = distp->fileline();
        AstNodeExpr* const distExprCopyp = distp->exprp()->cloneTreePure(false);
        const int distWidth = distp->exprp()->width();
        AstNodeExpr* const offsetp
            = newDistDraw(newDistRangeSize(irp, distWidth + 1, distp->exprp()->isSigned()),
                          distRangeBits(irp) + 1, distWidth);
        AstNodeExpr* const valuep = new AstAdd{fl, irp->lhsp()->cloneTreePure(false), offsetp};
        AstNodeExpr* const eqp = new AstEq{fl, distExprCopyp, valuep};
        eqp->user1(true);
        return eqp;
    }

    // Soft weighted bucket chain: select a bucket by bucketVar against cumulative weights.
    AstConstraintExpr* buildWeightedBucketChain(AstDist* distp,
                                                const std::vector<DistBucket>& buckets,
                                                AstVar* bucketVarp,
                                                const std::vector<AstNodeExpr*>& cumSums) {
        FileLine* const fl = distp->fileline();
        AstNodeExpr* chainp = nullptr;
        for (int i = static_cast<int>(buckets.size()) - 1; i >= 0; --i) {
            AstNodeExpr* constraintExprp;
            const AstInsideRange* const irp = VN_CAST(buckets[i].itemp->rangep(), InsideRange);
            if (irp && (distBoundRefsRandVar(irp->lhsp()) || distBoundRefsRandVar(irp->rhsp()))) {
                constraintExprp = newDistRangeMembership(distp, irp);
            } else if (irp) {
                constraintExprp = newUniformRangePick(distp, irp);
            } else {
                AstNodeExpr* const distExprCopyp = distp->exprp()->cloneTreePure(false);
                constraintExprp = new AstEq{fl, distExprCopyp,
                                            buckets[i].itemp->rangep()->cloneTreePure(false)};
                constraintExprp->user1(true);
            }
            if (!chainp) {
                chainp = constraintExprp;
            } else {
                AstNodeExpr* const condp
                    = new AstLte{fl, new AstVarRef{fl, bucketVarp, VAccess::READ}, cumSums[i]};
                condp->user1(true);
                chainp = new AstCond{fl, condp, constraintExprp, chainp};
                chainp->user1(true);
            }
        }
        AstConstraintExpr* const chainExprp = new AstConstraintExpr{fl, chainp};
        chainExprp->isDistChoice(true);
        return chainExprp;
    }

    // Replace AstDist with weighted bucket selection via AstConstraintIf chain.
    // Supports both constant and variable weight expressions.
    void lowerDistConstraints(AstNodeFTask* taskp, AstNodeConstraintItem* constrItemsp,
                              AstVar* randModeVarp, AstConstraintForeach* foreachp = nullptr) {
        // Keep each draw with its loop, including when the size and element phases clone it.
        const auto addStmt = [&](AstNodeStmt* stmtp) {
            if (foreachp) {
                foreachp->addPrecondsp(stmtp);
            } else {
                taskp->addStmtsp(stmtp);
            }
        };

        for (AstNodeConstraintItem* const itemp : VNList<AstNodeConstraintItem>{constrItemsp}) {
            // dist can appear inside an if/else or foreach constraint.
            if (AstConstraintIf* const cifp = VN_CAST(itemp, ConstraintIf)) {
                lowerDistConstraints(taskp, cifp->thensp(), randModeVarp, foreachp);
                if (cifp->elsesp()) {
                    lowerDistConstraints(taskp, cifp->elsesp(), randModeVarp, foreachp);
                }
                continue;
            }
            if (AstConstraintForeach* const cfep = VN_CAST(itemp, ConstraintForeach)) {
                lowerDistConstraints(taskp, cfep->bodyp(), randModeVarp, cfep);
                continue;
            }

            AstConstraintExpr* const constrExprp = VN_CAST(itemp, ConstraintExpr);
            if (!constrExprp) continue;

            // `cond -> x dist {...}` parses as ConstraintExpr(LogIf(cond, Dist)).
            // This pass only scans ConstraintExpr/If/Foreach for Dist, so lift the
            // LogIf chain into nested ConstraintIf first. Chains like
            // `a -> b -> dist` nest accordingly.
            if (AstLogIf* const topLogIfp = VN_CAST(constrExprp->exprp(), LogIf)) {
                AstNode* chainEndp = topLogIfp->rhsp();
                while (AstLogIf* const innerp = VN_CAST(chainEndp, LogIf)) {
                    chainEndp = innerp->rhsp();
                }
                if (VN_IS(chainEndp, Dist)) {
                    AstConstraintIf* const liftedp = liftLogIfChainToConstraintIf(topLogIfp);
                    constrExprp->replaceWith(liftedp);
                    VL_DO_DANGLING(pushDeletep(constrExprp), constrExprp);
                    lowerDistConstraints(taskp, liftedp->thensp(), randModeVarp, foreachp);
                    continue;
                }
            }

            AstDist* const distp = VN_CAST(constrExprp->exprp(), Dist);
            if (!distp) continue;

            FileLine* const fl = distp->fileline();

            const int weightBits = distWeightBits(distp);
            const int weightWidth = std::max(64, weightBits);
            AstNodeDType* const weightDtp
                = taskp->findBitDType(weightWidth, weightWidth, VSigning::UNSIGNED);
            std::vector<DistBucket> buckets = collectDistBuckets(distp, weightWidth);

            if (buckets.empty()) {
                // No value has a positive weight (IEEE 1800-2023 18.5.3).
                AstNodeExpr* const exprp = constrExprp->exprp();
                exprp->replaceWith(new AstConst{fl, AstConst::BitFalse{}});
                VL_DO_DANGLING(pushDeletep(exprp), exprp);
                continue;
            }

            AstConstraintExpr* const membershipp
                = new AstConstraintExpr{fl, newDistMembership(distp, constrExprp->isSoft())};
            membershipp->isSoft(constrExprp->isSoft());

            // The membership predicate owns size activation. The sampled bucket is a
            // preference among those values and has no independent sizing effect.
            if (auto* const usep = VN_CAST(distp->exprp(), CMethodHard)) {
                if (usep->method() == VCMethod::RANDOMIZER_SIZE_USE) {
                    usep->replaceWith(usep->fromp()->unlinkFrBack());
                    pushDeletep(usep);
                }
            }

            // Build totalWeight expression: w[0] + w[1] + ... + w[N-1]
            AstNodeExpr* totalWeightExprp = nullptr;
            for (auto& bucket : buckets) {
                if (!totalWeightExprp) {
                    totalWeightExprp = bucket.weightExprp->cloneTreePure(false);
                } else {
                    totalWeightExprp = new AstAdd{fl, totalWeightExprp,
                                                  bucket.weightExprp->cloneTreePure(false)};
                    totalWeightExprp->dtypep(weightDtp);
                }
            }

            // Store totalWeight in temp var (evaluated once, used twice)
            const int distId = m_distNum++;
            const std::string totalName = "__Vdist_total" + cvtToStr(distId);
            AstVar* const totalVarp = new AstVar{fl, VVarType::BLOCKTEMP, totalName, weightDtp};
            totalVarp->noSubst(true);
            totalVarp->lifetime(VLifetime::AUTOMATIC_EXPLICIT);
            totalVarp->funcLocal(true);
            totalVarp->isInternal(true);
            taskp->addDeclsp(totalVarp);
            addStmt(
                new AstAssign{fl, new AstVarRef{fl, totalVarp, VAccess::WRITE}, totalWeightExprp});

            // bucketVar = (random() % totalWeight) + 1
            const std::string bucketName = "__Vdist_bucket" + cvtToStr(distId);
            AstVar* const bucketVarp = new AstVar{fl, VVarType::BLOCKTEMP, bucketName, weightDtp};
            bucketVarp->noSubst(true);
            bucketVarp->lifetime(VLifetime::AUTOMATIC_EXPLICIT);
            bucketVarp->funcLocal(true);
            bucketVarp->isInternal(true);
            taskp->addDeclsp(bucketVarp);

            AstNodeExpr* const drawp = newDistDraw(new AstVarRef{fl, totalVarp, VAccess::READ},
                                                   weightBits, weightWidth);
            addStmt(new AstAssign{
                fl, new AstVarRef{fl, bucketVarp, VAccess::WRITE},
                new AstAdd{fl, new AstConst{fl, AstConst::WidthedValue{}, weightWidth, 1},
                           drawp}});

            // Build cumulative sum expressions forward: cumSum[i] = w[0]+...+w[i]
            std::vector<AstNodeExpr*> cumSums;
            AstNodeExpr* runningSump = nullptr;
            for (size_t i = 0; i < buckets.size(); ++i) {
                if (!runningSump) {
                    runningSump = buckets[i].weightExprp->cloneTreePure(false);
                } else {
                    runningSump = new AstAdd{fl, runningSump,
                                             buckets[i].weightExprp->cloneTreePure(false)};
                    runningSump->dtypep(weightDtp);
                }
                cumSums.push_back(runningSump->cloneTreePure(true));
            }

            AstConstraintExpr* const choicep
                = buildWeightedBucketChain(distp, buckets, bucketVarp, cumSums);
            // The common case still uses one sampled term. If it is infeasible, the
            // solver can sample the remaining positive weight, including feasible offsets
            // within a partially excluded range. Capture each term in this invocation's scope.
            // With up to two singleton alternatives, rejecting one leaves at most one
            // feasible value, already enforced by the distribution's membership constraint.
            if (buckets.size() > 2
                || std::any_of(buckets.begin(), buckets.end(), [](const DistBucket& bucket) {
                       return VN_IS(bucket.itemp->rangep(), InsideRange);
                   })) {
                const bool needsRank
                    = std::any_of(buckets.begin(), buckets.end(), [](const DistBucket& bucket) {
                          const AstInsideRange* const irp
                              = VN_CAST(bucket.itemp->rangep(), InsideRange);
                          return irp
                                 && (distBoundRefsRandVar(irp->lhsp())
                                     || distBoundRefsRandVar(irp->rhsp()));
                      });
                choicep->targetp(distp->exprp()->cloneTreePure(false));
                choicep->ticketp(new AstVarRef{fl, bucketVarp, VAccess::READ});
                for (const DistBucket& bucket : buckets) {
                    AstNodeExpr* termp = newDistMembershipTerm(distp, bucket.itemp->rangep());
                    AstNodeExpr* countp = nullptr;
                    AstNodeExpr* weightp = bucket.weightExprp->cloneTreePure(false);
                    const AstInsideRange* const irp = VN_CAST(bucket.itemp->rangep(), InsideRange);
                    if (irp) {
                        const int width = distp->exprp()->width();
                        // Keep solver-dependent endpoints in the same model as the sampled value.
                        const bool symbolic = distBoundRefsRandVar(irp->lhsp())
                                              || distBoundRefsRandVar(irp->rhsp());
                        countp = newDistRangeSize(irp, width + 1, distp->exprp()->isSigned(),
                                                  symbolic);
                        VL_DO_DANGLING(pushDeletep(weightp), weightp);
                        weightp = bucket.itemp->weightp()->cloneTreePure(false);
                        AstSFormatF* const offsetp
                            = new AstSFormatF{fl, "|@dist.offset|", false, nullptr};
                        AstAdd* const valuep
                            = new AstAdd{fl, irp->lhsp()->cloneTreePure(false), offsetp};
                        valuep->dtypep(distp->exprp()->dtypep());
                        valuep->user1(true);
                        AstEq* const eqp
                            = new AstEq{fl, distp->exprp()->cloneTreePure(false), valuep};
                        eqp->user1(true);
                        termp = new AstLogAnd{fl, termp, eqp};
                        termp->user1(true);
                    }
                    // Keep the rank test inside the original guard. An inactive branch
                    // must not restrict the size or endpoints of any range.
                    if (needsRank) {
                        AstSFormatF* const rulep
                            = new AstSFormatF{fl, "(__Vbv |@dist.rank-ok|)", false, nullptr};
                        termp = new AstLogAnd{fl, termp, rulep};
                        termp->user1(true);
                    }
                    AstDistItem* const itemp = new AstDistItem{fl, termp, weightp};
                    if (countp) itemp->countp(countp);
                    itemp->isWhole(bucket.itemp->isWhole());
                    choicep->addRetrysp(itemp);
                }
            }
            if (constrExprp->isSoft()) {
                // A relaxed or disabled distribution cannot select a value outside its own
                // positive-weight set. Keep its membership and its source-variable references
                // on the preference too, including state used only by a bucket weight.
                AstNodeExpr* const exprp
                    = new AstLogAnd{fl, membershipp->exprp()->cloneTreePure(false),
                                    choicep->exprp()->unlinkFrBack()};
                exprp->user1(true);
                choicep->exprp(exprp);
                choicep->isSoft(true);
            }
            AstNodeConstraintItem* const chainp = gateFrozenDist(choicep, distp, randModeVarp);
            if (chainp) static_cast<AstNodeConstraintItem*>(membershipp)->addNext(chainp);
            constrExprp->replaceWith(membershipp);
            VL_DO_DANGLING(pushDeletep(constrExprp), constrExprp);

            // Clean up nodes used only as clone templates (never inserted into tree)
            for (auto& bucket : buckets) {
                VL_DO_DANGLING(pushDeletep(bucket.weightExprp), bucket.weightExprp);
            }
            VL_DO_DANGLING(pushDeletep(runningSump), runningSump);
            // Last cumSum is unused (last bucket is unconditional default)
            pushDeletep(cumSums.back());
        }
    }

    // Add write_var calls for each array element after resizing it with array-size constraint
    AstNodeStmt* newArrayElemRefresh(FileLine* fl, AstVar* arrVarp, AstVar* genp) {
        AstNodeModule* const genModp = VN_AS(genp->user2p(), NodeModule);
        // Array elements of class data type are passed to the solver as separate
        // variables, so passing the original array variable is redundant, because it
        // won't be referenced
        const uint32_t unpackedDims = arrVarp->dtypep()->dimensions(false).second;
        if (VN_IS(SmtUtil::arrayElementDTypep(arrVarp->dtypep()), ClassRefDType)) return nullptr;
        AstCMethodHard* const methodp
            = new AstCMethodHard{fl, new AstVarRef{fl, genModp, genp, VAccess::READWRITE},
                                 VCMethod::RANDOMIZER_WRITE_VAR};
        methodp->dtypeSetVoid();

        AstNodeModule* const classp = VN_AS(arrVarp->user2p(), NodeModule);
        AstVarRef* const varRefp = new AstVarRef{fl, classp, arrVarp, VAccess::WRITE};
        varRefp->classOrPackagep(classp);
        methodp->addPinsp(varRefp);

        const size_t width = SmtUtil::arrayElementDTypep(arrVarp->dtypep())->width();

        methodp->addPinsp(new AstConst{fl, AstConst::Unsized64{}, width});
        AstNodeExpr* const varnamep
            = new AstCExpr{fl, AstCExpr::Pure{}, "\"" + m_modeVars.varNames.name(arrVarp) + "\"",
                           arrVarp->width()};
        varnamep->dtypep(arrVarp->dtypep());
        methodp->addPinsp(varnamep);
        methodp->addPinsp(new AstConst{fl, AstConst::Unsized64{}, unpackedDims});
        const RandomizeMode rmode = {.asUQuad = arrVarp->user1()};
        if (rmode.usesMode) {
            methodp->addPinsp(new AstConst{fl, AstConst::Unsized64{}, rmode.index});
        }

        return methodp->makeStmt();
    }

    AstNodeStmt* newPinSizeVariable(FileLine* const fl, AstVar* const arrVarp,
                                    AstVar* const genp) {
        AstNodeModule* const genModp = VN_AS(genp->user2p(), NodeModule);
        AstVar* const sizeVarp = phaseSizeVar(arrVarp);
        AstCMethodHard* const pinp
            = new AstCMethodHard{fl, new AstVarRef{fl, genModp, genp, VAccess::READWRITE},
                                 VCMethod::RANDOMIZER_PIN_VAR};
        pinp->dtypeSetVoid();
        AstCExpr* const namep = new AstCExpr{fl, AstCExpr::Pure{}, "\"" + sizeVarp->name() + "\""};
        namep->dtypeSetUInt32();
        pinp->addPinsp(namep);
        pinp->addPinsp(
            new AstConst{fl, AstConst::Unsized64{}, static_cast<uint64_t>(sizeVarp->width())});
        // sizeVarp may live in a base class when the constrained array is inherited; route the
        // reference through its declaring class so V3Scope can resolve it.
        AstVarRef* const sizeVarRefp = new AstVarRef{fl, sizeVarp, VAccess::READ};
        sizeVarRefp->classOrPackagep(VN_AS(sizeVarp->user2p(), NodeModule));
        pinp->addPinsp(sizeVarRefp);
        return pinp->makeStmt();
    }

    // A prior size exists only when every handle on the path is live and has the
    // concrete type that declares the next member. Build checks in access order.
    AstNodeExpr* guardSizeReceiver(AstMemberRef* fieldp) {
        FileLine* const fl = fieldp->fileline();
        AstNodeExpr* guardp = nullptr;
        if (AstMemberRef* const parentp = VN_CAST(fieldp->fromp(), MemberRef))
            guardp = guardSizeReceiver(parentp);
        const auto appendNonNull = [&](AstNodeExpr* receiverp) {
            AstNodeExpr* const livep
                = new AstNeq{fl, receiverp->cloneTree(false), new AstConst{fl, AstConst::Null{}}};
            guardp = guardp ? new AstLogAnd{fl, guardp, livep} : livep;
        };
        appendNonNull(fieldp->fromp());
        if (AstNodeExpr* const castp = V3Randomize::narrowReceiver(
                m_memberMap, fieldp->fromp(), VN_AS(fieldp->varp()->user2p(), Class))) {
            fieldp->fromp(castp);
            appendNonNull(castp);
        }
        return guardp;
    }

    void addFrozenSizePin(FileLine* const fl, AstVar* const keyp, AstFunc* const randomizep,
                          AstVar* const genp, AstVar* const randModeVarp) {
        const auto it = m_nestedSizeTargets.find(keyp);
        AstMemberRef* const targetp = it != m_nestedSizeTargets.end() ? it->second : nullptr;
        AstVar* const arrVarp = targetp ? targetp->varp() : keyp;
        AstNodeModule* const arrClassp = VN_AS(arrVarp->user2p(), NodeModule);
        AstNodeExpr* const arrRefp = targetp
                                         ? static_cast<AstNodeExpr*>(targetp->cloneTree(false))
                                         : new AstVarRef{fl, arrClassp, arrVarp, VAccess::READ};
        AstNodeExpr* modep = newAccessGate(arrRefp, false, randModeVarp, fl);
        const bool conditional = m_guardedSizeVars.count(phaseSizeVar(keyp));
        if (!conditional && VN_IS(modep, Const) && VN_AS(modep, Const)->isOne()) {
            pushDeletep(modep);
            pushDeletep(arrRefp);
            return;
        }
        AstNodeExpr* guardp = nullptr;
        if (targetp) {
            guardp = guardSizeReceiver(VN_AS(arrRefp, MemberRef));
            SmtUtil::narrowConstraintReceivers(m_memberMap, modep);
        }
        AstVar* const sizeVarp = phaseSizeVar(keyp);
        AstNodeModule* const sizeClassp = VN_AS(sizeVarp->user2p(), NodeModule);
        AstVarRef* const sizeWritep = new AstVarRef{fl, sizeClassp, sizeVarp, VAccess::WRITE};
        const VCMethod sizeMethod = VN_IS(arrVarp->dtypep()->skipRefp(), AssocArrayDType)
                                        ? VCMethod::ASSOC_SIZE
                                        : VCMethod::DYN_SIZE;
        AstCMethodHard* const currentSizep = new AstCMethodHard{fl, arrRefp, sizeMethod};
        currentSizep->dtypep(sizeVarp->dtypep());
        AstNodeStmt* const bodyp = new AstAssign{fl, sizeWritep, currentSizep};
        if (conditional) {
            auto* const priorp = new AstCStmt{fl};
            priorp->add(
                new AstVarRef{fl, VN_AS(genp->user2p(), NodeModule), genp, VAccess::READWRITE});
            priorp->add(".priorScopeSize(\"" + sizeVarp->name() + "\", ");
            priorp->add(new AstVarRef{fl, sizeClassp, sizeVarp, VAccess::READ});
            priorp->add(");");
            bodyp->addNext(priorp);
        }
        bodyp->addNext(
            new AstIf{fl, new AstLogNot{fl, modep}, newPinSizeVariable(fl, keyp, genp)});
        randomizep->addStmtsp(guardp ? new AstIf{fl, guardp, bodyp} : bodyp);
    }

    void collectSizeConstrainedArrays(AstClass* classp,
                                      VInsertionSet<AstVar*>& sizeArrayVars) const {
        while (classp) {
            const auto sizeArraysIt = m_sizeConstrainedArrays.find(classp);
            if (sizeArraysIt != m_sizeConstrainedArrays.end()) {
                sizeArrayVars.insert(sizeArraysIt->second.begin(), sizeArraysIt->second.end());
            }
            classp = classp->extendsp() ? classp->extendsp()->classp() : nullptr;
        }
    }

    // Arrays resized between the solve passes: size-constrained arrays and arrays resized
    // by class constraints, of classp and its base classes
    void collectSizePhaseArrays(AstClass* classp, VInsertionSet<AstVar*>& arrayVars) const {
        collectSizeConstrainedArrays(classp, arrayVars);
        for (; classp; classp = classp->extendsp() ? classp->extendsp()->classp() : nullptr) {
            const auto it = m_resizedArrays.find(classp);
            if (it != m_resizedArrays.end())
                arrayVars.insert(it->second.begin(), it->second.end());
        }
    }

    // After lowering .size(), a hard scalar constraint on just size proxies and state
    // has the same value after resizing. A basic fill of integral elements cannot affect it.
    static bool onlySizeConstraints(AstClass* classp) {
        // Constraint setup is virtual and inherited constraints may already have been lowered.
        if (classp->extendsp() || classp->isExtended()) return false;
        const auto needsValueSolve = [](AstNode* itemp) {
            if (const AstConstraintExpr* const exprp = VN_CAST(itemp, ConstraintExpr)) {
                return exprp->isSoft() || exprp->isDisableSoft();
            }
            if (const AstVarRef* const refp = VN_CAST(itemp, VarRef)) {
                return refp->varp()->rand().isRand()
                       || !refp->dtypep()->skipRefp()->isIntegralOrPacked();
            }
            return !itemp->isPure()
                   || !(VN_IS(itemp, Constraint) || VN_IS(itemp, ConstraintIf)
                        || VN_IS(itemp, Const) || VN_IS(itemp, Inside) || VN_IS(itemp, InsideRange)
                        || VN_IS(itemp, NodeUniop) || VN_IS(itemp, NodeBiop)
                        || VN_IS(itemp, Cond));
        };
        for (AstNode* const memberp : classp->memberspList()) {
            if (const AstVar* const varp = VN_CAST(memberp, Var)) {
                if (!varp->rand().isRand()) continue;
                const AstNodeDType* dtypep = varp->dtypep()->skipRefp();
                if (VN_IS(dtypep, DynArrayDType) || VN_IS(dtypep, QueueDType)) {
                    dtypep = dtypep->subDTypep()->skipRefp();
                }
                // Randomizing a nested object may invoke user code and modify state.
                if (!dtypep->isIntegralOrPacked()) return false;
            } else if (AstConstraint* const constraintp = VN_CAST(memberp, Constraint)) {
                if (!constraintp->itemsp() || constraintp->exists(needsValueSolve)) return false;
            }
        }
        return true;
    }

    void copyVariableRegistrations(AstFunc* sourcep, AstFunc* targetp, bool fromBase) {
        for (AstNodeStmt* const stmtp : sourcep->stmtspList()) {
            // The inheritance walk visits every base, including the original declaration.
            // An inline solve copies a single complete method, including inherited bindings.
            if (fromBase && m_inheritedRegistrations.count(stmtp)) continue;
            bool hasRegistration = false;
            bool foundClearConstraints = false;
            // stmtp is possibly begin containing a few statements
            stmtp->foreach([&](AstCMethodHard* methodp) {
                if (methodp->method() == VCMethod::RANDOMIZER_WRITE_VAR
                    || methodp->method() == VCMethod::RANDOMIZER_MARK_RANDC
                    || methodp->method() == VCMethod::RANDOMIZER_MARK_MEMBER_RANDC) {
                    hasRegistration = true;
                } else if (methodp->method() == VCMethod::RANDOMIZER_CLEARCONSTRAINTS) {
                    foundClearConstraints = true;
                }
            });
            UASSERT_OBJ(!(hasRegistration && foundClearConstraints), stmtp,
                        "Block containing both variable registration and constraint clearing");
            if (hasRegistration) {
                AstNodeStmt* const copyp = stmtp->cloneTree(false);
                targetp->addStmtsp(copyp);
                if (fromBase) m_inheritedRegistrations.insert(copyp);
            }
            if (foundClearConstraints) break;
        }
    }

    // Statement copying the randc cycle of generator fromp to generator top
    static AstNodeStmt* newRandcStateCopyp(AstVar* const top, AstVar* const fromp) {
        FileLine* const fl = top->fileline();
        AstCStmt* const stmtp = new AstCStmt{fl};
        stmtp->add(new AstVarRef{fl, VN_CAST(top->user2p(), NodeModule), top, VAccess::READWRITE});
        stmtp->add(".randcStateFrom(");
        stmtp->add(new AstVarRef{fl, VN_CAST(fromp->user2p(), NodeModule), fromp, VAccess::READ});
        stmtp->add(");");
        return stmtp;
    }
    // Statement setting whether the generator solves for the array sizes
    AstNodeStmt* newSizePhasep(AstVar* genp, const VInsertionSet<AstVar*>& arrays = {},
                               const RowArrays& rows = {}) {
        AstCStmt* const stmtp = new AstCStmt{genp->fileline()};
        stmtp->add(new AstVarRef{genp->fileline(), VN_CAST(genp->user2p(), NodeModule), genp,
                                 VAccess::READWRITE});
        std::string args;
        for (AstVar* const varp : arrays) {
            if (!args.empty()) args += ", ";
            args += "\"" + phaseSizeVar(varp)->name() + "\"";
        }
        for (const auto& entry : rows.storage) {
            if (entry.second && arrays.exists(entry.second)) continue;
            if (!args.empty()) args += ", ";
            args += "\"" + entry.first + "\"";
        }
        stmtp->add(args.empty() ? ".sizePhase(false);" : ".sizePhase(true, {" + args + "});");
        return stmtp;
    }
    static AstCExpr* newSolverCallp(AstVar* const genp) {
        AstCExpr* const callp = new AstCExpr{genp->fileline()};
        callp->dtypeSetBit();
        callp->add(new AstVarRef{genp->fileline(), VN_CAST(genp->user2p(), NodeModule), genp,
                                 VAccess::READWRITE});
        callp->add(".next(__Vm_rng)");
        return callp;
    }

    static AstVar* addSizeSolvep(FileLine* fl, AstFunc* randomizep, AstNodeExpr* solverCallp) {
        AstVar* const okp = new AstVar{fl, VVarType::BLOCKTEMP, "__Vsize_ok",
                                       randomizep->findBasicDType(VBasicDTypeKwd::BIT)};
        okp->funcLocal(true);
        randomizep->addDeclsp(okp);
        randomizep->addStmtsp(
            new AstAssign{fl, new AstVarRef{fl, okp, VAccess::WRITE}, solverCallp});
        return okp;
    }

    AstVar* addClassSizeSolvep(AstFunc* randomizep, AstVar* genp, AstVar* randModeVarp,
                               const VInsertionSet<AstVar*>& sizeArrayVars) {
        FileLine* const fl = randomizep->fileline();
        // Pin disabled arrays before solving so a conflicting size constraint fails.
        for (AstVar* const arrVarp : sizeArrayVars) {
            addFrozenSizePin(fl, arrVarp, randomizep, genp, randModeVarp);
        }
        return addSizeSolvep(fl, randomizep, newSolverCallp(genp));
    }

    AstNodeExpr* shapeRootExtent(FileLine* fl, AstVar* arrayp) const {
        if (AstVar* const sizep = VN_CAST(arrayp->user4p(), Var)) return newSizeRef(fl, sizep);
        // An array without a solver size keeps its current outer dimension.
        AstVarRef* const rootp
            = new AstVarRef{fl, VN_CAST(arrayp->user2p(), NodeModule), arrayp, VAccess::READ};
        AstCMethodHard* const sizep = new AstCMethodHard{fl, rootp, VCMethod::DYN_SIZE};
        sizep->dtypep(arrayp->findIntDType());
        sizep->user4(true);
        return sizep;
    }

    AstCMethodHard* newShapeTerm(FileLine* fl, AstVar* arrayp,
                                 const std::vector<AstNodeExpr*>& indices) {
        AstCMethodHard* const termp = new AstCMethodHard{
            fl, new AstConst{fl, AstConst::String{}, m_modeVars.varNames.name(arrayp)},
            VCMethod::RANDOMIZER_SHAPE_AT};
        termp->dtypep(arrayp->findIntDType());
        termp->user1(true);
        termp->addPinsp(shapeRootExtent(fl, arrayp));
        AstNodeDType* dtp = arrayp->dtypep()->skipRefp();
        for (AstNodeExpr* const indexp : indices) {
            dtp = dtp->subDTypep()->skipRefp();
            const AstQueueDType* const queuep = VN_CAST(dtp, QueueDType);
            uint32_t capacity = 0;
            if (queuep && queuep->boundp()
                && queuep->boundConst() < std::numeric_limits<int32_t>::max()) {
                capacity = static_cast<uint32_t>(queuep->boundConst()) + 1;
            }
            termp->addPinsp(indexp);
            termp->addPinsp(new AstConst{fl, capacity});
        }
        return termp;
    }

    // Project hard dimension constraints onto the sizes of possible subarrays before the
    // outer collection exists. The concrete subarrays are still checked after allocation.
    using ShapeGuards = std::vector<std::pair<AstNodeExpr*, bool>>;
    AstConstraintExpr* projectShapeClause(AstConstraintExpr* clausep, AstVar* iterablep,
                                          const std::vector<AstVar*>& iterators,
                                          const ShapeGuards& guards) {
        if (clausep->isSoft() || clausep->isDisableSoft() || !clausep->exprp()->isPure())
            return nullptr;
        AstConstraintExpr* const copyp = clausep->cloneTree(false);
        for (auto it = guards.rbegin(); it != guards.rend(); ++it) {
            AstNodeExpr* condp = it->first->cloneTree(false);
            FileLine* const fl = condp->fileline();
            if (!it->second) {
                AstLogNot* const notp = new AstLogNot{fl, condp};
                notp->user1(condp->user1());
                condp = notp;
            }
            AstLogIf* const predp = new AstLogIf{fl, condp, copyp->exprp()->unlinkFrBack()};
            predp->user1(true);
            copyp->exprp(predp);
        }
        std::vector<AstCMethodHard*> sizeCalls;
        copyp->exprp()->foreach([&](AstCMethodHard* methodp) { sizeCalls.push_back(methodp); });
        if (std::none_of(sizeCalls.begin(), sizeCalls.end(), [&](AstCMethodHard* p) {
                return SmtUtil::rowBasep(m_modeVars.varNames, p) != nullptr;
            })) {
            pushDeletep(copyp);
            return nullptr;
        }
        for (AstCMethodHard* const methodp : sizeCalls) {
            // Scope randomization normally reads the materialized outer size in a foreach.
            // During projection it is the size chosen by the current solver invocation.
            if (methodp->method() == VCMethod::DYN_SIZE) {
                if (const AstVarRef* const rootp = VN_CAST(methodp->fromp(), VarRef)) {
                    if (AstVar* const sizep = VN_CAST(rootp->varp()->user4p(), Var)) {
                        for (AstNode* p = methodp->aboveLoopp(); p && p != copyp;
                             p = p->aboveLoopp())
                            p->user1(true);
                        methodp->replaceWith(newSizeRef(methodp->fileline(), sizep));
                        pushDeletep(methodp);
                        continue;
                    }
                }
            }
            std::vector<AstNodeExpr*> indices;
            AstVarRef* const basep
                = VN_CAST(SmtUtil::rowBasep(m_modeVars.varNames, methodp, &indices), VarRef);
            // Only project dynamic, integral-indexed dimensions of a known root. State
            // containers and fields reached through handles retain their concrete semantics.
            if (!basep || indices.empty()
                || !std::all_of(indices.begin(), indices.end(), [](const AstNodeExpr* p) {
                       return p->width() == 32 && (VN_IS(p, VarRef) || VN_IS(p, Const));
                   })) {
                pushDeletep(copyp);
                return nullptr;
            }
            AstNodeDType* dtp = basep->dtypep()->skipRefp();
            for (size_t i = 0; i < indices.size(); ++i) {
                if (!VN_IS(dtp, DynArrayDType) && !VN_IS(dtp, QueueDType)) {
                    pushDeletep(copyp);
                    return nullptr;
                }
                dtp = dtp->subDTypep()->skipRefp();
            }
            std::vector<AstNodeExpr*> coordinates;
            for (auto i = indices.rbegin(); i != indices.rend(); ++i)
                coordinates.push_back((*i)->cloneTree(false));
            AstCMethodHard* const termp
                = newShapeTerm(methodp->fileline(), basep->varp(), coordinates);
            termp->dtypeFrom(methodp);
            methodp->replaceWith(termp);
            pushDeletep(methodp);
        }
        // A projection may mention state scalars and solver scalars. Container reads could
        // observe the old shape, and calls could be evaluated twice.
        if (copyp->exprp()->exists([](const AstNode* p) {
                if (VN_IS(p, VarRef) && !p->dtypep()->isIntegralOrPacked()) {
                    const AstCMethodHard* const sizep = VN_CAST(p->aboveLoopp(), CMethodHard);
                    return !sizep || sizep->method() != VCMethod::DYN_SIZE || !sizep->user4();
                }
                return VN_IS(p, NodeFTaskRef) || VN_IS(p, MemberRef) || VN_IS(p, NodeSel)
                       || VN_IS(p, Dist);
            })) {
            pushDeletep(copyp);
            return nullptr;
        }
        if (!iterators.empty()) {
            const auto indexRef = [&](size_t dimension) {
                AstVar* const iteratorp = iterators[dimension];
                FileLine* const fl = iteratorp->fileline();
                AstCMethodHard* const idxp
                    = new AstCMethodHard{fl, new AstConst{fl, 0}, VCMethod::RANDOMIZER_BOUND_INDEX,
                                         new AstConst{fl, static_cast<uint32_t>(dimension)}};
                idxp->dtypeFrom(iteratorp);
                idxp->user1(true);
                return idxp;
            };
            copyp->exprp()->foreach([&](AstVarRef* refp) {
                const auto it = std::find(iterators.begin(), iterators.end(), refp->varp());
                if (it == iterators.end()) return;
                for (AstNode* p = refp->aboveLoopp(); p && p != copyp; p = p->aboveLoopp())
                    p->user1(true);
                refp->replaceWith(indexRef(it - iterators.begin()));
                pushDeletep(refp);
            });
            FileLine* const fl = clausep->fileline();
            AstNodeExpr* inRangep = nullptr;
            for (size_t i = 0; i < iterators.size(); ++i) {
                AstNodeExpr* extentp;
                if (!i) {
                    extentp = shapeRootExtent(fl, iterablep);
                } else {
                    std::vector<AstNodeExpr*> coordinates;
                    for (size_t j = 0; j < i; ++j) coordinates.push_back(indexRef(j));
                    extentp = newShapeTerm(fl, iterablep, coordinates);
                }
                AstLt* const boundp = new AstLt{fl, indexRef(i), extentp};
                boundp->user1(true);
                inRangep = inRangep
                               ? static_cast<AstNodeExpr*>(new AstLogAnd{fl, inRangep, boundp})
                               : boundp;
                inRangep->user1(true);
            }
            AstNodeExpr* const predp = new AstLogIf{fl, inRangep, copyp->exprp()->unlinkFrBack()};
            predp->user1(true);
            AstCMethodHard* const allp
                = new AstCMethodHard{fl, predp, VCMethod::RANDOMIZER_BOUND_EACH,
                                     new AstConst{fl, static_cast<uint32_t>(iterators.size())}};
            allp->dtypeSetBit();
            allp->user1(true);
            copyp->exprp(allp);
        }
        return copyp;
    }

    void collectShapeClauses(AstNode* itemsp, AstVar* iterablep,
                             const std::vector<AstVar*>& iterators, ShapeGuards& guards,
                             AstNodeConstraintItem*& projectedp) {
        for (AstNode* p = itemsp; p; p = p->nextp()) {
            if (AstConstraintExpr* const singlep = VN_CAST(p, ConstraintExpr)) {
                projectedp = AstNode::addNextNull(
                    projectedp, projectShapeClause(singlep, iterablep, iterators, guards));
            } else if (AstConstraintIf* const ifp = VN_CAST(p, ConstraintIf)) {
                if (!ifp->condp()->isPure()) continue;
                guards.emplace_back(ifp->condp(), true);
                collectShapeClauses(ifp->thensp(), iterablep, iterators, guards, projectedp);
                guards.back().second = false;
                collectShapeClauses(ifp->elsesp(), iterablep, iterators, guards, projectedp);
                guards.pop_back();
            } else if (AstConstraintForeach* const loopp = VN_CAST(p, ConstraintForeach)) {
                if (iterablep) continue;
                AstForeachHeader* const headerp = loopp->headerp();
                AstVarRef* const basep = VN_CAST(headerp->fromp(), VarRef);
                if (!basep) continue;
                std::vector<AstVar*> iterators;
                AstNodeDType* dtp = basep->dtypep()->skipRefp();
                for (AstNode* elp = headerp->elementsp(); elp; elp = elp->nextp()) {
                    AstVar* const idxp = VN_CAST(elp, Var);
                    if (!idxp || (!VN_IS(dtp, DynArrayDType) && !VN_IS(dtp, QueueDType))) {
                        iterators.clear();
                        break;
                    }
                    iterators.push_back(idxp);
                    dtp = dtp->subDTypep()->skipRefp();
                }
                if (iterators.empty()) continue;
                collectShapeClauses(loopp->bodyp(), basep->varp(), iterators, guards, projectedp);
            }
        }
    }

    void addShapeDomain(AstNode* itemsp, AstVar* genp) {
        AstNodeConstraintItem* projectedp = nullptr;
        ShapeGuards guards;
        collectShapeClauses(itemsp, nullptr, {}, guards, projectedp);
        if (!projectedp) return;
        FileLine* const fl = itemsp->fileline();
        AstCExpr* const phasep = new AstCExpr{fl};
        phasep->dtypeSetBit();
        phasep->add(new AstVarRef{fl, VN_AS(genp->user2p(), NodeModule), genp, VAccess::READ});
        phasep->add(".sizePhase()");
        itemsp->addNext(new AstConstraintIf{fl, phasep, projectedp, nullptr});
    }

    RowArrays collectRowArrays(AstClass* classp) const {
        RowArrays rows;
        for (; classp; classp = classp->extendsp() ? classp->extendsp()->classp() : nullptr) {
            const auto it = m_rowArrays.find(classp);
            if (it == m_rowArrays.end()) continue;
            rows.storage.insert(it->second.storage.begin(), it->second.storage.end());
            rows.depth = std::max(rows.depth, it->second.depth);
        }
        return rows;
    }
    // The outer dimensions are now known. Register one size variable per active row,
    // solve with outer sizes pinned, then materialize those rows before the element solve.
    AstNodeStmt* newRowSizeSolve(FileLine* fl, size_t depth, AstVar* setupGenp, AstVar* solveGenp,
                                 AstVar* okp, const VInsertionSet<AstVar*>& arrays,
                                 const VInsertionSet<AstVar*>& sizes, AstNodeStmt* classSetupp,
                                 AstNodeStmt* inlineSetupp = nullptr) {
        const auto refp = [fl](AstVar* varp, VAccess access) {
            return new AstVarRef{fl, VN_CAST(varp->user2p(), NodeModule), varp, access};
        };
        AstNodeStmt* const clearp = implementConstraintsClear(fl, setupGenp);
        AstCStmt* const phasep = new AstCStmt{fl};
        phasep->add(refp(setupGenp, VAccess::READWRITE));
        phasep->add(".beginRowSizes();");
        clearp->addNext(phasep);
        if (classSetupp) clearp->addNext(classSetupp);
        if (setupGenp != solveGenp) {
            clearp->addNext(new AstAssign{fl, refp(solveGenp, VAccess::WRITE),
                                          refp(setupGenp, VAccess::READ)});
        }
        for (AstVar* const varp : arrays)
            clearp->addNext(newArrayElemRefresh(fl, varp, solveGenp));
        if (inlineSetupp) clearp->addNext(inlineSetupp);
        for (AstVar* const varp : sizes) clearp->addNext(newPinSizeVariable(fl, varp, solveGenp));
        AstCExpr* const solvep = new AstCExpr{fl};
        solvep->dtypeSetBit();
        solvep->add(refp(solveGenp, VAccess::READWRITE));
        const bool stdGen = solveGenp->basicp()->keyword() == VBasicDTypeKwd::RANDOM_STDGENERATOR;
        solvep->add(stdGen ? ".solveRowSizes()" : ".solveRowSizes(__Vm_rng)");
        clearp->addNext(new AstIf{fl, refp(okp, VAccess::READ),
                                  new AstAssign{fl, refp(okp, VAccess::WRITE), solvep}});
        if (depth > 1) {
            // Re-evaluate the same constraints after each enclosing dimension is materialized.
            AstLoop* const loopp = new AstLoop{fl};
            AstCExpr* const morep = new AstCExpr{fl};
            morep->dtypeSetBit();
            morep->add(refp(setupGenp, VAccess::READ));
            morep->add(".beforeRowDepth(" + cvtToStr(depth) + ")");
            AstNodeExpr* const condp = new AstLogAnd{fl, refp(okp, VAccess::READ), morep};
            loopp->addStmtsp(new AstLoopTest{fl, loopp, condp});
            loopp->addStmtsp(clearp);
            return loopp;
        }
        return clearp;
    }

    // Rebuild the element constraints against the final bounds and pin the sizes
    // chosen above. Each caller supplies the clear operation for its generator.
    AstNodeStmt* newElementSetupp(FileLine* fl, AstVar* genp, AstNodeStmt* clearp,
                                  AstNodeStmt* setupp, const VInsertionSet<AstVar*>& arrays) {
        clearp->addNext(newSizePhasep(genp));
        clearp->addNext(setupp);
        for (AstVar* const arrVarp : arrays) {
            clearp->addNext(newPinSizeVariable(fl, arrVarp, genp));
        }
        return clearp;
    }

public:
    // CONSTRUCTORS
    SolverSmtLowering(VMemberMap& memberMap, V3UniqueNames& uniqueNames,
                      const RandModeVars& modeVars, VNDeleter& deleter)
        : V3SolverLowering{memberMap, uniqueNames, modeVars, deleter}
        , m_needOrder{v3Global.rootp()->exists([](const AstNodeConstraintItem* itemp) {
            return itemp->exists(
                [](const AstNodeFTaskRef* callp) { return VN_IS(callp->taskp(), Func); });
        })} {
        v3Global.rootp()->foreach([&](AstClass* classp) {
            for (AstNode* const itemp : classp->memberspList()) {
                const AstFunc* const funcp = VN_CAST(itemp, Func);
                if (!funcp) continue;
                for (AstClass* basep = classp; basep->extendsp();) {
                    basep = basep->extendsp()->classp();
                    if (const AstFunc* const hiddenp
                        = VN_CAST(memberMap.findMember(basep, funcp->name()), Func)) {
                        m_hiddenFunctions.insert(hiddenp);
                    }
                }
            }
        });
    }
    ~SolverSmtLowering() override = default;

    // V3SolverLowering
    void prepareClass(AstClass* classp) override { createRandomGenerator(classp); }
    void startClass(AstClass*) override {
        m_writtenVars.clear();  // Each class has its own set of written variables
    }
    void lowerConstraintMethod(AstNodeModule* modp, AstConstraint* constrp,
                               AstCMethodHard* nodep) override {
        // Replace '.size()' of a constrained array with a solver size variable
        FileLine* const fl = nodep->fileline();
        if (nodep->fromp()->user1() && !SmtUtil::isSolveBeforeItem(nodep)
            && (nodep->method() == VCMethod::ASSOC_SIZE
                || nodep->method() == VCMethod::DYN_SIZE)) {
            AstClass* const classp = VN_AS(modp, Class);
            std::vector<AstNodeExpr*> indices;
            if (AstNodeExpr* const arrayp = SmtUtil::objectFieldArrayp(nodep)) {
                recordRowArray(m_rowArrays[classp], arrayp);
                return;
            }
            if (AstNodeExpr* const basep
                = SmtUtil::rowBasep(m_modeVars.varNames, nodep, &indices, true)) {
                recordRowArray(m_rowArrays[classp], basep,
                               SmtUtil::rowSolveDepth(basep, indices.size()));
                return;
            }
            AstVarRef* const queueVarRefp = VN_CAST(nodep->fromp(), VarRef);
            AstMemberRef* const memberp = VN_CAST(nodep->fromp(), MemberRef);
            bool wasCreated = false;
            AstVar* sizeVarp = nullptr;
            if (queueVarRefp) {
                sizeVarp = createOrGetSizeVar(queueVarRefp->varp(), fl, nodep->findIntDType(),
                                              wasCreated);
                if (m_modeVars.hasRootAliasSize(queueVarRefp->varp())) {
                    m_guardedSizeVars.insert(sizeVarp);
                }

            } else if (memberp && nodep->method() == VCMethod::DYN_SIZE) {
                sizeVarp = nestedSizeVar(classp, memberp, wasCreated);
            }
            if (!sizeVarp) return;
            if (nodep->method() == VCMethod::DYN_SIZE && hasSizeGuard(nodep))
                m_guardedSizeVars.insert(sizeVarp);
            AstNodeDType* const arrayDTypep = nodep->fromp()->dtypep();
            // Each constraining class needs its own resize operation, even when a sibling
            // has already created the inherited array's shared size variable.
            AstVar* const keyp = memberp ? sizeVarp : queueVarRefp->varp();
            const bool needsResize = nodep->method() == VCMethod::DYN_SIZE
                                     && m_constraintResizes[constrp].insert(keyp).second;
            if (needsResize) {
                m_resizedArrays[classp].insert(keyp);
                AstTask* resizerTaskp = VN_AS(constrp->user3p(), Task);
                if (!resizerTaskp) {
                    resizerTaskp = newResizeConstrainedArrayTask(classp, constrp->name());
                    constrp->user3p(resizerTaskp);
                }
                AstVarRef* const sizeVarRefp = new AstVarRef{
                    fl, VN_AS(sizeVarp->user2p(), NodeModule), sizeVarp, VAccess::READ};
                AstCMethodHard* const resizep = new AstCMethodHard{
                    fl, nodep->fromp()->unlinkFrBack(), VCMethod::DYN_RESIZE, sizeVarRefp};
                resizep->dtypep(nodep->findVoidDType());
                if (m_modeVars.isNestedConstraint(constrp)) {
                    SmtUtil::narrowConstraintReceivers(m_memberMap, resizep);
                }
                resizerTaskp->addStmtsp(new AstStmtExpr{fl, resizep});
            }
            if (wasCreated || needsResize) {
                constrp->addItemsp(sizeDomainConstraint(fl, sizeVarp, arrayDTypep));
            }
            nodep->replaceWith(newSizeRef(fl, sizeVarp, true));
            VL_DO_DANGLING(nodep->deleteTree(), nodep);
        }
    }
    AstNodeExpr* lowerClassRandomize(AstClass* nodep, AstFunc* randomizep,
                                     AstVar* randModeVarp) override {
        m_distNum = 0;
        FileLine* const fl = nodep->fileline();
        AstNodeExpr* beginValp = nullptr;
        AstVar* genp = SmtUtil::getRandomGenerator(nodep);
        if (genp) {
            const bool sizesOnly = m_resizedArrays.count(nodep) && onlySizeConstraints(nodep);
            // Phase 1: Process all constraints (create tasks, run ConstraintExprVisitor)
            // Setup task refs are NOT added to setupAllTaskp here -- done in phase 2
            AstTask* const prepareArraysTaskp = createPrepareConstrainedArraysTask(nodep);
            nodep->foreachMember([&](AstClass* const classp, AstConstraint* const constrp) {
                AstTask* taskp = VN_AS(constrp->user2p(), Task);
                if (!taskp) {
                    taskp = newSetupConstraintTask(classp, constrp->name());
                    constrp->user2p(taskp);
                }

                if (AstTask* const resizeTaskp = VN_CAST(constrp->user3p(), Task)) {
                    AstTask* const resizeAllTaskp = getCreateAggrResizeTask(nodep);
                    AstTaskRef* const resizeTaskRefp
                        = new AstTaskRef{constrp->fileline(), resizeTaskp};
                    resizeTaskRefp->classOrPackagep(classp);
                    resizeAllTaskp->addStmtsp(
                        m_modeVars.wrapIfOwner(m_memberMap, constrp,
                                               m_modeVars.wrapConstraintMode(
                                                   nodep, constrp, resizeTaskRefp->makeStmt())));
                }

                if (constrp->itemsp()) expandUniqueElementList(constrp->itemsp());
                if (constrp->itemsp()) {
                    lowerDistConstraints(taskp, constrp->itemsp(), randModeVarp);
                }
                VInsertionSet<AstVar*>& sizeArrays = m_sizeConstrainedArrays[classp];
                if (constrp->itemsp()) {
                    if (!collectRowArrays(classp).empty()) addShapeDomain(constrp->itemsp(), genp);
                    AstBegin* const holderp = SmtUtil::newItemsHolderp(
                        constrp->fileline(), constrp->itemsp()->unlinkFrBackWithNext());
                    taskp->addStmtsp(m_modeVars.wrapConstraintMode(nodep, constrp, holderp));
                    const bool copied = m_modeVars.isNestedConstraint(constrp);
                    std::vector<AstNode*> nativeBlocks;
                    ConstraintExprVisitor{m_modeVars.varNames,
                                          m_needOrder,
                                          m_hiddenFunctions,
                                          m_guardedSizeVars,
                                          classp,
                                          m_memberMap,
                                          holderp->declsp(),
                                          nullptr,
                                          genp,
                                          randModeVarp,
                                          m_writtenVars,
                                          &m_uniqueConstraintId,
                                          m_uniqueNames,
                                          randomizep,
                                          &sizeArrays,
                                          prepareArraysTaskp,
                                          taskp,
                                          copied ? &nativeBlocks : nullptr,
                                          m_modeVars.receiverList(constrp),
                                          m_modeVars.receiverSlot(classp)};
                    SmtUtil::replaceWithLowered(holderp);
                    if (copied) {
                        SmtUtil::narrowConstraintReceivers(m_memberMap, taskp);
                        for (AstNode* const blockp : nativeBlocks) {
                            SmtUtil::narrowConstraintReceivers(m_memberMap, blockp);
                        }
                    }
                }
            });

            // Phase 2: Add setup task refs in depth order (deepest first = lowest priority)
            // Ensures outer-scope soft constraints override inner-scope (IEEE 18.5.13)
            {
                // Count nesting depth by GLOBAL_CONSTRAINT_SEPARATOR occurrences
                const auto constraintDepth = [](const AstConstraint* constrp) {
                    int depth = 0;
                    size_t pos = 0;
                    while ((pos = constrp->name().find(GLOBAL_CONSTRAINT_SEPARATOR, pos))
                           != std::string::npos) {
                        ++depth;
                        pos += std::strlen(GLOBAL_CONSTRAINT_SEPARATOR);
                    }
                    return depth;
                };
                int maxDepth = 0;
                nodep->foreachMember([&](AstClass* const, AstConstraint* const constrp) {
                    maxDepth = std::max(maxDepth, constraintDepth(constrp));
                });
                AstTask* const setupAllTaskp
                    = SmtUtil::getCreateConstraintSetupFunc(nodep, m_memberMap);
                if (m_modeVars.receiverSlot(nodep))
                    V3Randomize::addReceiverWalk(m_modeVars, m_memberMap, setupAllTaskp, nodep);
                for (int d = maxDepth; d >= 0; --d) {
                    nodep->foreachMember(
                        [&](AstClass* const classp, AstConstraint* const constrp) {
                            if (m_modeVars.receiverList(constrp) || constraintDepth(constrp) != d)
                                return;
                            AstTask* const taskp = VN_AS(constrp->user2p(), Task);
                            AstTaskRef* const setupTaskRefp
                                = new AstTaskRef{constrp->fileline(), taskp};
                            setupTaskRefp->classOrPackagep(classp);
                            setupAllTaskp->addStmtsp(m_modeVars.wrapIfOwner(
                                m_memberMap, constrp, setupTaskRefp->makeStmt()));
                        });
                }
            }
            // For derived classes: clone write_var calls from parent's randomize()
            // and save every array that has is size-constrained array to generate
            // array element refresh later
            VInsertionSet<AstVar*> sizeArrayVars;
            if (nodep->extendsp()) {
                AstClass* parentClassp = nodep->extendsp()->classp();
                collectSizeConstrainedArrays(parentClassp, sizeArrayVars);
                while (parentClassp) {
                    AstFunc* const parentRandomizep
                        = V3Randomize::findClassSolve(m_memberMap, parentClassp);
                    if (parentRandomizep)
                        copyVariableRegistrations(parentRandomizep, randomizep, true);
                    parentClassp
                        = parentClassp->extendsp() ? parentClassp->extendsp()->classp() : nullptr;
                }
            }
            randomizep->addStmtsp(implementConstraintsClear(fl, genp));

            const auto sizeArraysIt = m_sizeConstrainedArrays.find(nodep);
            if (sizeArraysIt != m_sizeConstrainedArrays.end()) {
                for (AstVar* const arrVarp : sizeArraysIt->second) sizeArrayVars.insert(arrVarp);
            }
            AstTask* const setupAllTaskp
                = SmtUtil::getCreateConstraintSetupFunc(nodep, m_memberMap);
            if (!sizeArrayVars.empty() && prepareArraysTaskp->stmtsp()) {
                AstNodeStmt* const preparep = (new AstTaskRef{fl, prepareArraysTaskp})->makeStmt();
                // A size-constrained array always has a preceding write_var registration.
                for (AstNode* const stmtp : randomizep->stmtspList()) {  // LCOV_EXCL_BR_LINE
                    bool writesArray = false;
                    stmtp->foreach([&](AstCMethodHard* methodp) {
                        writesArray |= methodp->method() == VCMethod::RANDOMIZER_WRITE_VAR;
                    });
                    if (!writesArray) continue;
                    stmtp->addHereThisAsNext(preparep);
                    break;
                }
            }
            // __VBasicRand runs after the resize, so the elements of an array resized by a
            // class constraint are randomized after the first solve too
            VInsertionSet<AstVar*> phaseArrayVars = sizeArrayVars;
            collectSizePhaseArrays(nodep, phaseArrayVars);
            const RowArrays rowArrays = collectRowArrays(nodep);
            refreshRowInputs(fl, rowArrays, randomizep, genp);
            if (!phaseArrayVars.empty() || !rowArrays.empty()) {
                randomizep->addStmtsp(newSizePhasep(genp, phaseArrayVars, rowArrays));
            }
            AstTaskRef* const setupTaskRefp = new AstTaskRef{fl, setupAllTaskp};
            randomizep->addStmtsp(setupTaskRefp->makeStmt());

            if (!phaseArrayVars.empty() || !rowArrays.empty()) {
                AstVar* const sizeOkVarp
                    = addClassSizeSolvep(randomizep, genp, randModeVarp, phaseArrayVars);
                if (AstTask* const resizeAllTaskp
                    = VN_AS(m_memberMap.findMember(nodep, "__Vresize_constrained_arrays"), Task)) {
                    randomizep->addStmtsp(
                        new AstIf{fl, new AstVarRef{fl, sizeOkVarp, VAccess::READ},
                                  (new AstTaskRef{fl, resizeAllTaskp})->makeStmt(), nullptr});
                }
                if (!rowArrays.empty()) {
                    addDirectRowArrays(sizeArrayVars, rowArrays);
                    randomizep->addStmtsp(newRowSizeSolve(
                        fl, rowArrays.depth, genp, genp, sizeOkVarp, sizeArrayVars, phaseArrayVars,
                        (new AstTaskRef{fl, setupAllTaskp})->makeStmt()));
                }
                beginValp = new AstVarRef{fl, sizeOkVarp, VAccess::READ};
                if (sizesOnly && sizeArrayVars.empty() && rowArrays.empty()) {
                    randomizep->addStmtsp(newSizePhasep(genp));
                } else {
                    FileLine* const solveFl = randomizep->fileline();
                    for (AstVar* const arrVarp : sizeArrayVars) {
                        randomizep->addStmtsp(newArrayElemRefresh(solveFl, arrVarp, genp));
                    }
                    randomizep->addStmtsp(newElementSetupp(
                        solveFl, genp, implementConstraintsClear(solveFl, genp),
                        (new AstTaskRef{fl, setupAllTaskp})->makeStmt(), phaseArrayVars));
                    // The caller places the final solve before or after basic randomization.
                    beginValp = new AstAnd{fl, beginValp, newSolverCallp(genp)};
                }
            } else {
                beginValp = newSolverCallp(genp);
            }
            if (randModeVarp) {
                AstNodeModule* const randModeClassp = VN_AS(randModeVarp->user2p(), Class);
                AstNodeFTask* const newp
                    = VN_AS(m_memberMap.findMember(randModeClassp, "new"), NodeFTask);
                UASSERT_OBJ(newp, randModeClassp, "No new() in class");
                addSetRandMode(newp, genp, randModeVarp);
            }
            if (AstVar* const staticRandModeVarp = getStaticRandModeVar(nodep)) {
                // Wire the shared static rand_mode queue into the class generator.
                AstNodeFTask* const newp = VN_AS(m_memberMap.findMember(nodep, "new"), NodeFTask);
                UASSERT_OBJ(newp, nodep, "No new() in class");
                addSetStaticRandMode(newp, genp, staticRandModeVarp);
            }
        } else {
            beginValp = new AstConst{fl, AstConst::WidthedValue{}, 32, 1};
        }

        addUpdateRandVarsBody(nodep, randomizep);
        return beginValp;
    }
    void addAfterClassSolve(AstClass* nodep, AstFunc* randomizep) override {
        VInsertionSet<AstVar*> phaseArrayVars;
        collectSizePhaseArrays(nodep, phaseArrayVars);
        // Resize fallback without a size phase. Must run after the solver .next() that sets
        // the size variable.
        if (!phaseArrayVars.empty()) return;
        if (AstTask* const resizeAllTaskp
            = VN_AS(m_memberMap.findMember(nodep, "__Vresize_constrained_arrays"), Task)) {
            AstTaskRef* const resizeTaskRefp = new AstTaskRef{nodep->fileline(), resizeAllTaskp};
            randomizep->addStmtsp(resizeTaskRefp->makeStmt());
        }
    }
    void lowerInlineRandomize(AstNodeFTaskRef* nodep, AstClass* classp, AstFunc* randomizeFuncp,
                              AstNode* capturedTreep, const AstVar* thisVarp,
                              AstNodeExpr* basicRandomizeFuncCallp) override {
        AstVar* const classGenp = SmtUtil::getRandomGenerator(classp);
        AstVar* const localGenp
            = new AstVar{nodep->fileline(), VVarType::BLOCKTEMP, "randomizer",
                         classp->findBasicDType(VBasicDTypeKwd::RANDOM_GENERATOR)};
        localGenp->funcLocal(true);

        // Add constraints clearing code
        if (classGenp) {
            // Clone write_var calls from main randomize() for path-connected variables
            AstFunc* const mainRandomizep = V3Randomize::findClassSolve(m_memberMap, classp);
            if (mainRandomizep) copyVariableRegistrations(mainRandomizep, randomizeFuncp, false);
            randomizeFuncp->addStmtsp(
                implementConstraintsClear(randomizeFuncp->fileline(), classGenp));
        }

        randomizeFuncp->addDeclsp(localGenp);

        // The randc cycle is per object, not per call (IEEE 1800-2023 18.4.2): the class
        // generator keeps it between calls, or a generator member made for it
        AstVar* randcStatep = nullptr;
        if (classp->existsMember(
                [](const AstClass*, const AstVar* varp) { return varp->rand().isRandC(); })) {
            randcStatep = classGenp;
            if (!randcStatep) {
                static const char* const name = "__Vrandc_state";
                AstClass* basep = classp;
                while (basep->extendsp()) basep = basep->extendsp()->classp();
                randcStatep = VN_CAST(m_memberMap.findMember(basep, name), Var);
                if (!randcStatep) {
                    randcStatep
                        = new AstVar{basep->fileline(), VVarType::MEMBER, name,
                                     basep->findBasicDType(VBasicDTypeKwd::RANDOM_GENERATOR)};
                    randcStatep->user2p(basep);
                    basep->addMembersp(randcStatep);
                    m_memberMap.insert(basep, randcStatep);
                }
                randomizeFuncp->addStmtsp(newRandcStateCopyp(localGenp, randcStatep));
            }
        }

        // Copy (derive) class constraints if present
        AstNodeStmt* classSetupp = nullptr;
        if (classGenp) {
            AstTask* const constrSetupFuncp
                = SmtUtil::getCreateConstraintSetupFunc(classp, m_memberMap);
            AstTaskRef* const callp = new AstTaskRef{nodep->fileline(), constrSetupFuncp};
            classSetupp = callp->makeStmt();
            randomizeFuncp->addStmtsp(classSetupp);
            randomizeFuncp->addStmtsp(new AstAssign{
                nodep->fileline(), new AstVarRef{nodep->fileline(), localGenp, VAccess::WRITE},
                new AstVarRef{nodep->fileline(), VN_AS(classGenp->user2p(), NodeModule), classGenp,
                              VAccess::READ}});
        }

        // Set rand mode if present (not needed if classGenp exists and was copied)
        AstVar* const randModeVarp = RandModeVars::randModeVarp(classp);
        if (!classGenp && randModeVarp) addSetRandMode(randomizeFuncp, localGenp, randModeVarp);
        if (!classGenp) {
            if (AstVar* const sVarp = getStaticRandModeVar(classp)) {
                addSetStaticRandMode(randomizeFuncp, localGenp, sVarp);
            }
        }

        // Generate constraint setup code and a hardcoded call to the solver
        AstBegin* const holderp = SmtUtil::newItemsHolderp(nodep->fileline(), capturedTreep);
        lowerDistConstraints(randomizeFuncp, VN_AS(holderp->declsp(), NodeConstraintItem),
                             randModeVarp);
        capturedTreep = holderp->declsp();  // The first item may be replaced
        AstBegin* const setupBlockp
            = new AstBegin{nodep->fileline(), "__Vsetup_constraints", holderp, true};
        randomizeFuncp->addStmtsp(setupBlockp);

        // Pre-scan captured tree for .size on dynamic/assoc arrays and replace
        // with size variables, using shared createOrGetSizeVar helper.
        // After CaptureVisitor, fromp() of .size is AstMemberRef (not VarRef),
        // so extract the underlying variable from the MemberRef chain.
        // Collect the class-wide resize call and the with-block's own resize
        // statements to run after a successful solver call.
        AstNodeStmt* resizeStmtsp = nullptr;
        if (AstTask* const resizeAllTaskp
            = VN_AS(m_memberMap.findMember(classp, "__Vresize_constrained_arrays"), Task)) {
            resizeStmtsp = (new AstTaskRef{nodep->fileline(), resizeAllTaskp})->makeStmt();
        }
        RowArrays rowArrays = collectRowArrays(classp);
        VInsertionSet<AstVar*> resizedArrays;  // Arrays resized by this 'with' block
        {
            std::vector<AstCMethodHard*> sizeMethodps;
            capturedTreep->foreachAndNext([&](AstCMethodHard* methodp) {
                if ((methodp->method() == VCMethod::DYN_SIZE
                     || methodp->method() == VCMethod::ASSOC_SIZE)
                    && !SmtUtil::isSolveBeforeItem(methodp)) {
                    sizeMethodps.push_back(methodp);
                }
            });
            for (AstCMethodHard* const methodp : sizeMethodps) {
                std::vector<AstNodeExpr*> indices;
                if (AstNodeExpr* const arrayp = SmtUtil::objectFieldArrayp(methodp)) {
                    recordRowArray(rowArrays, arrayp);
                    continue;
                }
                if (AstNodeExpr* const basep
                    = SmtUtil::rowBasep(m_modeVars.varNames, methodp, &indices, true)) {
                    recordRowArray(rowArrays, basep,
                                   SmtUtil::rowSolveDepth(basep, indices.size()));
                    continue;
                }
                // Extract array variable from fromp (VarRef or MemberRef after capture)
                AstVar* arrVarp = nullptr;
                AstNodeExpr* const rootExprp = methodp->fromp();
                if (SmtUtil::hasStateContainer(rootExprp)) continue;
                if (AstMemberRef* memberRefp = VN_CAST(rootExprp, MemberRef)) {
                    arrVarp = memberRefp->varp();
                    while (VN_IS(memberRefp->fromp(), MemberRef)) {
                        memberRefp = VN_CAST(memberRefp->fromp(), MemberRef);
                    }
                    // Only variables that are part of object that randomize is called on shall be
                    // randomized (18.6.1), skip randomization if deepest variable is reference to
                    // __Vthis
                    const AstNodeExpr* const fromp = memberRefp->fromp();
                    if (const AstVarRef* const varRefp = VN_CAST(fromp, VarRef)) {
                        if (varRefp->varp() == thisVarp) continue;
                    } else {
                        fromp->v3warn(E_UNSUPPORTED, "Unsupported: Unsupported size constraint "
                                                     "inside 'with' statement of type "
                                                         << fromp->dtypep()->prettyTypeNameQ());
                    }
                } else if (AstVarRef* const varRefp = VN_CAST(rootExprp, VarRef)) {
                    arrVarp = varRefp->varp();
                }
                if (!arrVarp) continue;
                // Only handle rand-declared dynamic/assoc array variables
                if (!arrVarp->rand().isRandomizable()) continue;
                // Do not randomize associative array size (IEEE 18.4)
                if (VN_IS(arrVarp->dtypep()->skipRefp(), AssocArrayDType)) continue;
                FileLine* const fl = methodp->fileline();
                bool wasCreated = false;
                AstMemberRef* const memberp = VN_CAST(rootExprp, MemberRef);
                AstVar* const sizeVarp
                    = memberp
                          ? nestedSizeVar(classp, memberp, wasCreated)
                          : createOrGetSizeVar(arrVarp, fl, methodp->findIntDType(), wasCreated);
                if (!sizeVarp) continue;
                if (hasSizeGuard(methodp)) m_guardedSizeVars.insert(sizeVarp);
                if (resizedArrays.insert(memberp ? sizeVarp : arrVarp)) {
                    capturedTreep->addNext(
                        sizeDomainConstraint(fl, sizeVarp, rootExprp->dtypep()));
                    AstCMethodHard* const resizep
                        = new AstCMethodHard{fl, rootExprp->unlinkFrBack(), VCMethod::DYN_RESIZE,
                                             newSizeRef(fl, sizeVarp)};
                    resizep->dtypep(methodp->findVoidDType());
                    resizeStmtsp = AstNode::addNext(resizeStmtsp, new AstStmtExpr{fl, resizep});
                }
                methodp->replaceWith(newSizeRef(fl, sizeVarp, true));
                VL_DO_DANGLING(methodp->deleteTree(), methodp);
            }
        }

        // A pristine copy of the with-block's own constraint tree, taken before any
        // mutation, in case a size phase (below) needs to re-lower it a second time
        // against post-resize arrays.
        if (rowArrays.depth) addShapeDomain(holderp->declsp(), localGenp);
        AstBegin* const capturedClonep = holderp->cloneTree(false);

        // Arrays that gain a size var from THIS with-block's own inline .size()==expr
        // constraint (as opposed to a class-level one) and are also referenced by a
        // unique{} constraint here; see the m_sizeConstrainedArraysp comment in
        // ConstraintExprVisitor::visit(AstConstraintUnique). Merged below with any
        // class-level size-constrained arrays.
        VInsertionSet<AstVar*> allSizeArrays;
        expandUniqueElementList(holderp->declsp());
        ConstraintExprVisitor{m_modeVars.varNames, m_needOrder,   m_hiddenFunctions,
                              m_guardedSizeVars,   classp,        m_memberMap,
                              holderp->declsp(),   setupBlockp,   localGenp,
                              randModeVarp,        m_writtenVars, &m_uniqueConstraintId,
                              m_uniqueNames,       nullptr,       &allSizeArrays};
        SmtUtil::replaceWithLowered(holderp);

        // A with-block touching a size-constrained array (class-level, or made so by
        // its own inline .size()==expr above) needs the same two-phase solve as the
        // plain randomize() path above: solve once to pin down sizes, resize, then
        // rebuild and solve again so unique{}/element constraints see the arrays'
        // final (post-resize) length rather than their pre-solve (usually empty) one.
        FileLine* const fl = nodep->fileline();
        collectSizeConstrainedArrays(classp, allSizeArrays);
        // Arrays resized between the solves; __VBasicRand runs after the resize
        VInsertionSet<AstVar*> phaseArrays = allSizeArrays;
        collectSizePhaseArrays(classp, phaseArrays);
        phaseArrays.insert(resizedArrays.begin(), resizedArrays.end());
        const bool needsSizePhase = !phaseArrays.empty() || !rowArrays.empty();
        AstVar* const retVarp = randomizeFuncp->fvarp();

        if (needsSizePhase) {
            if (classSetupp) {
                classSetupp->addHereThisAsNext(newSizePhasep(classGenp, phaseArrays, rowArrays));
            } else {
                setupBlockp->addHereThisAsNext(newSizePhasep(localGenp, phaseArrays, rowArrays));
            }
            // __VBasicRand runs as its own statement after the resize and before the final
            // solve, so the solver values of constrained elements override its fill
            AstVar* const basicOkVarp = new AstVar{fl, VVarType::BLOCKTEMP, "__Vbasic_ok",
                                                   classp->findBasicDType(VBasicDTypeKwd::BIT)};
            basicOkVarp->funcLocal(true);
            randomizeFuncp->addDeclsp(basicOkVarp);

            AstVar* const finalOkVarp = new AstVar{fl, VVarType::BLOCKTEMP, "__Vfinal_ok",
                                                   classp->findBasicDType(VBasicDTypeKwd::BIT)};
            finalOkVarp->funcLocal(true);
            randomizeFuncp->addDeclsp(finalOkVarp);

            // First pass: solve to determine sizes
            refreshRowInputs(fl, rowArrays, randomizeFuncp, localGenp);
            AstVar* const sizeOkVarp
                = addClassSizeSolvep(randomizeFuncp, localGenp, randModeVarp, phaseArrays);

            // Resize constrained arrays before rebuilding constraints: both any
            // class-wide resize task (class-level size constraints) and this
            // with-block's own inline-size resize statements.
            if (resizeStmtsp) {
                AstIf* const ifp
                    = new AstIf{fl, new AstVarRef{fl, sizeOkVarp, VAccess::READ}, resizeStmtsp};
                randomizeFuncp->addStmtsp(ifp);
            }

            if (!rowArrays.empty()) {
                VInsertionSet<AstVar*> arrays = allSizeArrays;
                addDirectRowArrays(arrays, rowArrays);
                AstBegin* const rowSetupp = setupBlockp->cloneTree(false);
                rowSetupp->name(m_uniqueNames.get("__Vrow_setup"));
                randomizeFuncp->addStmtsp(newRowSizeSolve(
                    fl, rowArrays.depth, classGenp ? classGenp : localGenp, localGenp, sizeOkVarp,
                    arrays, phaseArrays, classSetupp ? classSetupp->cloneTree(false) : nullptr,
                    rowSetupp));
            }

            // Clear this call's constraints, then rebuild them fresh against the
            // resized arrays: the class's own constraints (re-copied from a freshly
            // re-run class setup, if any), and this with-block's own constraints
            // (re-lowered from the pristine clone snapshotted above).
            {
                AstCMethodHard* const clearp
                    = new AstCMethodHard{fl, new AstVarRef{fl, localGenp, VAccess::READWRITE},
                                         VCMethod::RANDOMIZER_CLEARCONSTRAINTS};
                clearp->dtypeSetVoid();
                randomizeFuncp->addStmtsp(clearp->makeStmt());
            }
            randomizeFuncp->addStmtsp(newSizePhasep(localGenp));
            if (classGenp) {
                randomizeFuncp->addStmtsp(newSizePhasep(classGenp));
                randomizeFuncp->addStmtsp(implementConstraintsClear(fl, classGenp));
                AstTask* const constrSetupFuncp2
                    = SmtUtil::getCreateConstraintSetupFunc(classp, m_memberMap);
                randomizeFuncp->addStmtsp((new AstTaskRef{fl, constrSetupFuncp2})->makeStmt());
                randomizeFuncp->addStmtsp(
                    new AstAssign{fl, new AstVarRef{fl, localGenp, VAccess::WRITE},
                                  new AstVarRef{fl, VN_AS(classGenp->user2p(), NodeModule),
                                                classGenp, VAccess::READ}});
            }

            // Refresh array element tables after resize, on localGenp -- AFTER the
            // classGenp copy above, so this overwrites whatever (possibly now-stale,
            // pre-resize) entry that copy brought in. write_var's compile-time,
            // once-ever registration (AstVar::user3()) does not re-run on the second
            // lowering pass below, so it is redone here by hand, same as the
            // class-level pattern above.
            for (AstVar* const arrVarp : phaseArrays) {
                // The size var itself needs write_var'ing here too, unconditionally:
                // the pin below always references it by name, but nothing else in
                // THIS with-block's own (re-)lowered tree is guaranteed to touch it --
                // unlike the class-level pattern, where the class's constraint setup
                // always re-asserts the arr.size() == expr equality (and so always
                // write_vars the size var as a side effect), a with-block that adds
                // unique{} to an array sized by a *different* call/constraint has no
                // size-var reference of its own to trigger that.
                if (AstVar* const sizeVarp = phaseSizeVar(arrVarp)) {
                    AstCMethodHard* const sizeMethodp
                        = new AstCMethodHard{fl, new AstVarRef{fl, localGenp, VAccess::READWRITE},
                                             VCMethod::RANDOMIZER_WRITE_VAR};
                    sizeMethodp->dtypeSetVoid();
                    AstNodeModule* const sizeClassp = VN_AS(sizeVarp->user2p(), NodeModule);
                    AstVarRef* const sizeVarRefp
                        = new AstVarRef{fl, sizeClassp, sizeVarp, VAccess::WRITE};
                    sizeVarRefp->classOrPackagep(sizeClassp);
                    sizeMethodp->addPinsp(sizeVarRefp);
                    sizeMethodp->addPinsp(new AstConst{fl, AstConst::Unsized64{},
                                                       static_cast<uint64_t>(sizeVarp->width())});
                    AstNodeExpr* const sizeNamep = new AstCExpr{
                        fl, AstCExpr::Pure{}, "\"" + sizeVarp->name() + "\"", sizeVarp->width()};
                    sizeMethodp->addPinsp(sizeNamep);
                    sizeMethodp->addPinsp(new AstConst{fl, AstConst::Unsized64{}, 0});
                    randomizeFuncp->addStmtsp(sizeMethodp->makeStmt());
                }
                // __VBasicRand randomizes the elements of an array without element constraints
                if (!allSizeArrays.exists(arrVarp)) continue;

                if (VN_IS(SmtUtil::arrayElementDTypep(arrVarp->dtypep()), ClassRefDType)) continue;
                AstCMethodHard* const methodp
                    = new AstCMethodHard{fl, new AstVarRef{fl, localGenp, VAccess::READWRITE},
                                         VCMethod::RANDOMIZER_WRITE_VAR};
                methodp->dtypeSetVoid();

                AstNodeModule* const arrClassp = VN_AS(arrVarp->user2p(), NodeModule);
                AstVarRef* const varRefp = new AstVarRef{fl, arrClassp, arrVarp, VAccess::WRITE};
                varRefp->classOrPackagep(arrClassp);
                methodp->addPinsp(varRefp);

                const uint32_t dimension = arrVarp->dtypep()->dimensions(false).second;

                const size_t width = SmtUtil::arrayElementDTypep(arrVarp->dtypep())->width();
                methodp->addPinsp(new AstConst{fl, AstConst::Unsized64{}, width});
                AstNodeExpr* const varnamep = new AstCExpr{
                    fl, AstCExpr::Pure{}, "\"" + m_modeVars.varNames.name(arrVarp) + "\"",
                    arrVarp->width()};
                varnamep->dtypep(arrVarp->dtypep());
                methodp->addPinsp(varnamep);
                methodp->addPinsp(new AstConst{fl, AstConst::Unsized64{}, dimension});

                randomizeFuncp->addStmtsp(methodp->makeStmt());
            }

            for (const auto& entry : rowArrays.storage) {
                AstVar* const varp = entry.second;
                if (varp && !phaseArrays.exists(varp)) {
                    randomizeFuncp->addStmtsp(newArrayElemRefresh(fl, varp, localGenp));
                }
            }

            expandUniqueElementList(capturedClonep->declsp());
            AstBegin* const elementSetupBlockp
                = new AstBegin{fl, "__Vsetup_constraints", capturedClonep, true};
            randomizeFuncp->addStmtsp(elementSetupBlockp);
            ConstraintExprVisitor{m_modeVars.varNames,
                                  m_needOrder,
                                  m_hiddenFunctions,
                                  m_guardedSizeVars,
                                  classp,
                                  m_memberMap,
                                  capturedClonep->declsp(),
                                  elementSetupBlockp,
                                  localGenp,
                                  randModeVarp,
                                  m_writtenVars,
                                  &m_uniqueConstraintId,
                                  m_uniqueNames,
                                  nullptr};
            SmtUtil::replaceWithLowered(capturedClonep);

            // Pin the sizes so the final solve can't move them
            for (AstVar* const arrVarp : phaseArrays) {
                randomizeFuncp->addStmtsp(newPinSizeVariable(fl, arrVarp, localGenp));
            }

            // On a failed size solve, neither basic randomization nor an element solve may
            // change fields. The next call still sees the normal solver phase set above.
            AstIf* const afterSizep = new AstIf{fl, new AstVarRef{fl, sizeOkVarp, VAccess::READ}};
            afterSizep->addThensp(new AstAssign{fl, new AstVarRef{fl, basicOkVarp, VAccess::WRITE},
                                                basicRandomizeFuncCallp});
            afterSizep->addThensp(new AstAssign{fl, new AstVarRef{fl, finalOkVarp, VAccess::WRITE},
                                                newSolverCallp(localGenp)});
            afterSizep->addThensp(
                new AstAssign{fl, new AstVarRef{fl, retVarp, VAccess::WRITE},
                              new AstAnd{fl, new AstVarRef{fl, basicOkVarp, VAccess::READ},
                                         new AstVarRef{fl, finalOkVarp, VAccess::READ}}});
            afterSizep->addElsesp(new AstAssign{fl, new AstVarRef{fl, retVarp, VAccess::WRITE},
                                                new AstConst{fl, 0}});
            randomizeFuncp->addStmtsp(afterSizep);
        } else {
            VL_DO_DANGLING(capturedClonep->deleteTree(), capturedClonep);

            // Call the solver and set return value
            AstCExpr* const solverCallp = newSolverCallp(localGenp);
            randomizeFuncp->addStmtsp(
                new AstAssign{fl, new AstVarRef{fl, retVarp, VAccess::WRITE},
                              new AstAnd{fl, basicRandomizeFuncCallp, solverCallp}});

            // Resize constrained arrays only when solver succeeds
            if (resizeStmtsp) {
                AstIf* const ifp
                    = new AstIf{fl, new AstVarRef{fl, retVarp, VAccess::READ}, resizeStmtsp};
                randomizeFuncp->addStmtsp(ifp);
            }
        }
        if (randcStatep) randomizeFuncp->addStmtsp(newRandcStateCopyp(randcStatep, localGenp));
    }

    struct ScopeSizeUse final {
        // Conditions selecting this occurrence, with true for an inverted condition.
        std::vector<std::pair<AstNodeExpr*, bool>> guards;
        bool soft = false;
        AstCMethodHard* sitep = nullptr;
        AstConstraintIf* selectorp = nullptr;
        bool iterated = false;
        std::vector<AstVar*> bounds;
    };

    struct ScopeSizeRules final {
        std::vector<ScopeSizeUse> uses;
        bool uncertain = false;
        bool unconditional = false;
        bool fixedBeforeLoops = false;
    };

    static bool readsScopeArray(AstNodeExpr* exprp, AstVar* arrayp) {
        return exprp->exists([arrayp](const AstVarRef* refp) { return refp->varp() == arrayp; });
    }

    // IEEE 1800-2023 18.5.7.1: .size() inside that array's foreach is state.
    static bool scopeSizeIsIterative(AstCMethodHard* sizep, AstVar* arrayp, AstBegin* holderp) {
        for (AstNode* p = sizep->aboveLoopp(); p != holderp; p = p->aboveLoopp()) {
            const AstConstraintForeach* const loopp = VN_CAST(p, ConstraintForeach);
            if (!loopp) continue;
            const AstVarRef* const refp = VN_CAST(loopp->headerp()->fromp(), VarRef);
            if (refp && refp->varp() == arrayp) return true;
        }
        return false;
    }

    static bool independentScopeSizeGuard(AstNodeExpr* exprp, AstVar* arrayp) {
        return exprp->isPure() && !readsScopeArray(exprp, arrayp)
               && !exprp->exists([](const AstNode* nodep) {
                      if (const auto* const methodp = VN_CAST(nodep, CMethodHard)) {
                          return methodp->method() != VCMethod::DYN_SIZE;
                      }
                      if (const auto* const callp = VN_CAST(nodep, NodeFTaskRef)) {
                          const AstNodeFTask* const taskp = callp->taskp();
                          if (!VN_IS(callp, FuncRef) || !taskp || taskp->dpiImport()) return true;
                          // A function of its inputs can be used in both the constraint
                          // and its activation rule without introducing an implicit array read.
                          return taskp->exists([](const AstNode* subp) {
                              if (const AstNodeVarRef* const refp = VN_CAST(subp, NodeVarRef)) {
                                  return !refp->varp()->isFuncLocal();
                              }
                              return VN_IS(subp, NodeFTaskRef);
                          });
                      }
                      return false;
                  });
    }

    // The solver chooses the indexed value that activates a size constraint,
    // together with any hard foreach rules on that value.
    static bool scopeElementGuard(AstNodeExpr* exprp, AstVar* arrayp) {
        if (!exprp->isPure() || !readsScopeArray(exprp, arrayp)) return false;
        return !exprp->exists([&](const AstNode* nodep) {
            if (VN_IS(nodep, NodeFTaskRef) || VN_IS(nodep, CMethodHard)) return true;
            const AstVarRef* const refp = VN_CAST(nodep, VarRef);
            if (!refp || refp->varp() != arrayp) return false;
            const AstNodeSel* const selp = VN_CAST(refp->backp(), NodeSel);
            return !selp || !SmtUtil::isFrontElementSel(selp) || selp->fromp() != refp
                   || !selp->dtypep()->skipRefp()->isIntegralOrPacked();
        });
    }

    static bool scopeSizeGuard(AstNodeExpr* exprp, AstVar* arrayp) {
        return independentScopeSizeGuard(exprp, arrayp) || scopeElementGuard(exprp, arrayp);
    }

    // A comparison of extents is a size constraint even if it is written as an
    // inequality, or if the operands were widened during width resolution.
    static bool scopeSizePredicate(AstNodeExpr* exprp, AstVar* arrayp) {
        if (AstLogAnd* const andp = VN_CAST(exprp, LogAnd)) {
            // Both conjuncts must hold. An independent guard can restrict an
            // interval, but cannot make the alternative true on its own.
            const auto part = [arrayp](AstNodeExpr* operandp) {
                return independentScopeSizeGuard(operandp, arrayp)
                       || scopeSizePredicate(operandp, arrayp);
            };
            return part(andp->lhsp()) && part(andp->rhsp());
        }
        if (!(VN_IS(exprp, Eq) || VN_IS(exprp, Neq) || VN_IS(exprp, Lt) || VN_IS(exprp, LtS)
              || VN_IS(exprp, Lte) || VN_IS(exprp, LteS) || VN_IS(exprp, Gt) || VN_IS(exprp, GtS)
              || VN_IS(exprp, Gte) || VN_IS(exprp, GteS))) {
            return false;
        }
        bool readsSize = false;
        const bool otherUse = exprp->exists([&](const AstVarRef* refp) {
            if (refp->varp() != arrayp) return false;
            const AstCMethodHard* const methodp = VN_CAST(refp->backp(), CMethodHard);
            if (!methodp || methodp->method() != VCMethod::DYN_SIZE || methodp->fromp() != refp) {
                return true;
            }
            // An expression can bypass a size read under a conditional or function call.
            for (const AstNode* p = methodp->aboveLoopp(); p != exprp; p = p->aboveLoopp()) {
                if (VN_IS(p, Cond) || VN_IS(p, LogAnd) || VN_IS(p, LogOr) || VN_IS(p, LogIf)
                    || VN_IS(p, NodeFTaskRef))
                    return true;
            }
            readsSize = true;
            return false;
        });
        return readsSize && !otherUse;
    }

    // An OR of allowable sizes is still a size constraint. Each independent
    // disjunct must be false for it to require resizing.
    static bool addScopeSizeAlternative(AstNodeExpr* exprp, AstVar* arrayp, ScopeSizeUse& use) {
        if (scopeSizeGuard(exprp, arrayp)) {
            use.guards.emplace_back(exprp, true);
            return true;
        }
        if (AstLogOr* const orp = VN_CAST(exprp, LogOr)) {
            return addScopeSizeAlternative(orp->lhsp(), arrayp, use)
                   && addScopeSizeAlternative(orp->rhsp(), arrayp, use);
        }
        return scopeSizePredicate(exprp, arrayp);
    }

    static bool scopeSizeUse(AstCMethodHard* sizep, AstBegin* holderp, AstVar* arrayp,
                             ScopeSizeUse& use) {
        use.sitep = sizep;
        AstNode* childp = sizep;
        for (AstNode* p = sizep->aboveLoopp(); p != holderp; childp = p, p = p->aboveLoopp()) {
            AstNodeExpr* guardp = nullptr;
            bool invert = false;
            if (AstConstraintIf* const ifp = VN_CAST(p, ConstraintIf)) {
                if (childp == ifp->condp()) {
                    for (AstNode* operandp = sizep; operandp != ifp->condp();) {
                        AstNode* const parentp = operandp->aboveLoopp();
                        if (AstLogAnd* const andp = VN_CAST(parentp, LogAnd)) {
                            AstNodeExpr* const otherp
                                = operandp == andp->lhsp() ? andp->rhsp() : andp->lhsp();
                            if (!scopeSizeGuard(otherp, arrayp)) return false;
                            use.guards.emplace_back(otherp, false);
                        }
                        operandp = parentp;
                    }
                    // Inside a condition the size can constrain the outcome only
                    // when the two branches do not agree. Use decidable hard
                    // predicates; a foreach or a soft branch has a separate phase.
                    for (AstNode* const listp : {ifp->thensp(), ifp->elsesp()}) {
                        for (AstNode* itemp = listp; itemp; itemp = itemp->nextp()) {
                            AstConstraintExpr* const branchp = VN_CAST(itemp, ConstraintExpr);
                            if (!branchp || branchp->isSoft() || branchp->isDisableSoft()
                                || !branchp->exprp()->isPure()
                                || branchp->exprp()->exists([](const AstNode* exprp) {
                                       return VN_IS(exprp, Dist) || VN_IS(exprp, NodeFTaskRef);
                                   }))
                                return false;
                        }
                    }
                    use.selectorp = ifp;
                    continue;
                }
                guardp = ifp->condp();
                for (AstNode* const stmtp : ifp->elsespList()) invert |= childp == stmtp;
            } else if (AstCond* const condp = VN_CAST(p, Cond)) {
                if (childp == condp->condp()) return false;
                guardp = condp->condp();
                invert = childp == condp->elsep();
            } else if (AstLogIf* const implyp = VN_CAST(p, LogIf)) {
                if (childp == implyp->lhsp()) return false;
                guardp = implyp->lhsp();
            } else if (AstLogOr* const orp = VN_CAST(p, LogOr)) {
                guardp = childp == orp->lhsp() ? orp->rhsp() : orp->lhsp();
                if (!addScopeSizeAlternative(guardp, arrayp, use)) return false;
                continue;
            } else if (const AstConstraintForeach* const loopp = VN_CAST(p, ConstraintForeach)) {
                AstNodeExpr* const overp = loopp->headerp()->fromp();
                // Within its own foreach the array's size is state. Other rows of a
                // randomized collection can still change in a later size phase.
                if (overp->exists(
                        [](const AstVarRef* refp) { return refp->varp()->isStdRandomizeArg(); })) {
                    AstNodeDType* dtp = overp->dtypep()->skipRefp();
                    for (AstNode* indexp = loopp->headerp()->elementsp(); indexp;
                         indexp = indexp->nextp()) {
                        if (!VN_IS(dtp, UnpackArrayDType)) {
                            const AstVarRef* const basep = VN_CAST(overp, VarRef);
                            if (!basep || basep->varp() == arrayp
                                || loopp->headerp()->elementsp()->nextp())
                                return false;
                            use.bounds.push_back(basep->varp());
                            break;
                        }
                        dtp = dtp->subDTypep()->skipRefp();
                    }
                }
                use.iterated = true;
            } else if (AstConstraintExpr* const exprp = VN_CAST(p, ConstraintExpr)) {
                if (exprp->isDisableSoft()) return false;
                use.soft |= exprp->isSoft();
            }
            if (!guardp) continue;
            if (!scopeSizeGuard(guardp, arrayp)) return false;
            use.guards.emplace_back(guardp, invert);
        }
        return true;
    }

    // A symbolic condition is evaluated in the solver. Keep state handle reads
    // inside a host-side guard while formatting that condition's branch.
    static void guardScopePredicate(AstNodeExpr* exprp, bool inverted = false) {
        if (VN_IS(exprp, LogAnd) || VN_IS(exprp, LogOr) || VN_IS(exprp, LogIf)) {
            auto* const binaryp = VN_AS(exprp, NodeBiop);
            guardScopePredicate(binaryp->lhsp(), inverted != VN_IS(exprp, LogIf));
            guardScopePredicate(binaryp->rhsp(), inverted);
            return;
        }
        if (AstLogNot* const notp = VN_CAST(exprp, LogNot)) {
            guardScopePredicate(notp->lhsp(), !inverted);
            return;
        }
        if (AstCond* const condp = VN_CAST(exprp, Cond)) {
            guardScopePredicate(condp->thenp(), inverted);
            guardScopePredicate(condp->elsep(), inverted);
            return;
        }
        if (VN_IS(exprp, Dist)) return;
        std::vector<AstNodeExpr*> receivers;
        exprp->foreach([&](AstMemberRef* fieldp) {
            AstNodeExpr* const fromp = fieldp->fromp();
            if (fieldp->user1() || fromp->user1() || !fromp->isPure()
                || !VN_IS(fromp->dtypep()->skipRefp(), ClassRefDType))
                return;
            receivers.push_back(fromp);
        });
        if (receivers.empty()) return;
        FileLine* const fl = exprp->fileline();
        VNRelinker handle;
        exprp->unlinkFrBack(&handle);
        AstNodeExpr* resultp = exprp;
        // A nested member is visited before its receiver, leaving the root guard outside.
        for (AstNodeExpr* const receiverp : receivers) {
            AstNodeExpr* const livep
                = new AstNeq{fl, receiverp->cloneTree(false), new AstConst{fl, AstConst::Null{}}};
            if (resultp->width() != 1) {
                AstNodeExpr* const boolp = new AstRedOr{fl, resultp};
                boolp->user1(resultp->user1());
                resultp = boolp;
            }
            AstCond* const condp
                = new AstCond{fl, livep, resultp, new AstConst{fl, AstConst::BitTrue{}, inverted}};
            condp->user1(resultp->user1());
            resultp = condp;
        }
        handle.relink(resultp);
    }

    // Express the hard leaves of an if/else as implications for the size solver.
    // Keep the original conditional for element solving and soft-constraint activation.
    void collectGuardedSizePredicates(AstNode* itemp, AstNodeExpr* guardp, AstBegin* scratchp) {
        for (; itemp; itemp = itemp->nextp()) {
            if (AstConstraintIf* const ifp = VN_CAST(itemp, ConstraintIf)) {
                if (!ifp->condp()->isPure()) continue;
                const auto branch = [&](AstNode* childrenp, bool inverted) {
                    if (!childrenp) return;
                    FileLine* const fl = ifp->fileline();
                    AstNodeExpr* condp = ifp->condp()->cloneTree(false);
                    if (inverted) condp = new AstLogNot{fl, condp};
                    if (guardp) condp = new AstLogAnd{fl, guardp->cloneTree(false), condp};
                    condp->user1(true);
                    collectGuardedSizePredicates(childrenp, condp, scratchp);
                    pushDeletep(condp);
                };
                branch(ifp->thensp(), false);
                branch(ifp->elsesp(), true);
            } else if (AstConstraintExpr* const exprp = VN_CAST(itemp, ConstraintExpr)) {
                if (!guardp || exprp->isSoft() || exprp->isDisableSoft()) continue;
                FileLine* const fl = exprp->fileline();
                AstNodeExpr* const implicationp
                    = new AstLogIf{fl, guardp->cloneTree(false), exprp->exprp()->cloneTree(false)};
                implicationp->user1(true);
                AstConstraintExpr* const leafp = new AstConstraintExpr{fl, implicationp};
                leafp->user1(true);
                scratchp->addDeclsp(leafp);
            }
        }
    }

    static std::set<AstVar*> projectScopeElementBounds(AstBegin* holderp,
                                                       std::set<AstCMethodHard*>& extents) {
        std::set<AstVar*> indexedAlternatives;
        VInsertionSet<AstNodeSel*> selections;
        holderp->foreach([&](AstCMethodHard* methodp) {
            if (methodp->method() != VCMethod::DYN_SIZE) return;
            const AstVarRef* const basep = VN_CAST(methodp->fromp(), VarRef);
            if (!basep || !basep->varp()->isStdRandomizeArg()) return;
            ScopeSizeUse use;
            if (!scopeSizeUse(methodp, holderp, basep->varp(), use)) return;
            for (const auto& guard : use.guards) {
                if (!scopeElementGuard(guard.first, basep->varp())) continue;
                indexedAlternatives.insert(basep->varp());
                guard.first->foreach([&](AstVarRef* refp) {
                    if (refp->varp() == basep->varp()) {
                        selections.insert(VN_AS(refp->backp(), NodeSel));
                    }
                });
            }
        });
        // SMT arrays are total. Outside the prospective SV extent an integral
        // element reads as zero, even before the queue has been resized.
        for (AstNodeSel* const selp : selections) {
            FileLine* const fl = selp->fileline();
            AstCMethodHard* const sizep
                = new AstCMethodHard{fl, selp->fromp()->cloneTree(false), VCMethod::DYN_SIZE};
            sizep->dtypeSetInt();
            sizep->user1(true);
            extents.insert(sizep);
            AstNodeExpr* const validp = new AstLt{fl, selp->bitp()->cloneTree(false), sizep};
            validp->user1(true);
            AstNodeExpr* const defaultp
                = new AstEq{fl, selp->cloneTree(false),
                            new AstConst{fl, AstConst::WidthedValue{}, selp->width(), 0}};
            defaultp->user1(true);
            AstNodeExpr* const termp = new AstLogOr{fl, validp, defaultp};
            termp->user1(true);
            // This derived bound can be emitted outside the source selection's
            // short-circuit arm. An unavailable state index contributes no bound.
            guardScopePredicate(termp, true);
            AstConstraintExpr* const boundp = new AstConstraintExpr{fl, termp};
            boundp->user1(true);
            AstNode* itemp = selp->aboveLoopp();
            while (!VN_IS(itemp, NodeConstraintItem)) itemp = itemp->aboveLoopp();
            itemp->addNextHere(boundp);
        }
        return indexedAlternatives;
    }

    // Repeating a pure hard predicate independent of the index has exactly one
    // effect: the predicate is required if the collection has any elements.
    void liftInvariantSizes(AstBegin* holderp, std::set<AstCMethodHard*>& extents) {
        std::vector<AstConstraintForeach*> loops;
        holderp->foreach([&](AstConstraintForeach* loopp) { loops.push_back(loopp); });
        const std::set<AstVar*> indexedAlternatives = projectScopeElementBounds(holderp, extents);
        std::map<AstVar*, std::set<AstVar*>> dependencies;
        for (AstConstraintForeach* const loopp : loops) {
            const AstVarRef* const basep = VN_CAST(loopp->headerp()->fromp(), VarRef);
            if (!basep || !basep->varp()->isStdRandomizeArg()) continue;
            for (AstNode* itemp = loopp->bodyp(); itemp; itemp = itemp->nextp()) {
                itemp->foreach([&](const AstCMethodHard* methodp) {
                    const AstVarRef* const targetp = VN_CAST(methodp->fromp(), VarRef);
                    if (methodp->method() == VCMethod::DYN_SIZE && targetp
                        && targetp->varp() != basep->varp()
                        && targetp->varp()->isStdRandomizeArg()) {
                        dependencies[targetp->varp()].insert(basep->varp());
                    }
                });
            }
        }
        const auto cyclic = [&](AstVar* rootp) {
            std::vector<AstVar*> pending{rootp};
            std::set<AstVar*> visited;
            while (!pending.empty()) {
                AstVar* const currentp = pending.back();
                pending.pop_back();
                if (!visited.insert(currentp).second) continue;
                const auto found = dependencies.find(currentp);
                if (found == dependencies.end()) continue;
                for (AstVar* const parentp : found->second) {
                    if (parentp == rootp) return true;
                    pending.push_back(parentp);
                }
            }
            return false;
        };
        for (AstConstraintForeach* const loopp : loops) {
            AstForeachHeader* const headerp = loopp->headerp();
            AstVarRef* const basep = VN_CAST(headerp->fromp(), VarRef);
            AstVar* const indexp = VN_CAST(headerp->elementsp(), Var);
            if (!basep || !basep->varp()->isStdRandomizeArg() || !indexp || indexp->nextp())
                continue;
            const AstNodeDType* const dtp = basep->dtypep()->skipRefp();
            if (!VN_IS(dtp, QueueDType) && !VN_IS(dtp, DynArrayDType)) continue;
            // The source is not materialized while choosing dimensions. Project
            // hard indexed constraints into the symbolic domain of the iterator.
            std::vector<AstNode*> clauses;
            for (AstNode* itemp = loopp->bodyp(); itemp; itemp = itemp->nextp()) {
                clauses.push_back(itemp);
            }
            AstBegin* const scratchp = new AstBegin{loopp->fileline(), "", nullptr, true};
            const bool inCycle = cyclic(basep->varp());
            const bool indexed = indexedAlternatives.count(basep->varp());
            if (inCycle || indexed) {
                collectGuardedSizePredicates(loopp->bodyp(), nullptr, scratchp);
                for (AstNode* itemp = scratchp->declsp(); itemp; itemp = itemp->nextp()) {
                    clauses.push_back(itemp);
                }
            }
            bool needsElement = false;
            for (AstNode* const itemp : clauses) {
                const AstConstraintExpr* const exprp = VN_CAST(itemp, ConstraintExpr);
                if (!exprp || exprp->isSoft() || exprp->isDisableSoft()) continue;
                needsElement |= exprp->exprp()->exists([&](const AstCMethodHard* methodp) {
                    const AstVarRef* const refp = VN_CAST(methodp->fromp(), VarRef);
                    return methodp->method() == VCMethod::DYN_SIZE && refp
                           && refp->varp() != basep->varp() && refp->varp()->isStdRandomizeArg();
                }) && exprp->exprp()->exists([&](const AstVarRef* refp) {
                    return refp->varp() == indexp;
                });
            }
            needsElement = indexed || (needsElement && inCycle);
            AstNode* bodyp = nullptr;
            for (AstNode* const itemp : clauses) {
                AstConstraintExpr* const exprp = VN_CAST(itemp, ConstraintExpr);
                if (exprp && !exprp->isSoft() && !exprp->isDisableSoft()
                    && exprp->exprp()->isPure()
                    && exprp->exprp()->exists([](const AstCMethodHard* methodp) {
                           const AstVarRef* const argp = VN_CAST(methodp->fromp(), VarRef);
                           return methodp->method() == VCMethod::DYN_SIZE && argp
                                  && argp->varp()->isStdRandomizeArg();
                       })
                    && !exprp->exprp()->exists([&](const AstNode* nodep) {
                           if (VN_IS(nodep, Dist) || VN_IS(nodep, NodeFTaskRef)) return true;
                           const AstVarRef* const refp = VN_CAST(nodep, VarRef);
                           return refp
                                  && (refp->varp() == basep->varp() || refp->varp() == indexp);
                       })) {
                    bodyp = AstNode::addNextNull(bodyp, itemp->unlinkFrBack());
                } else if (needsElement && exprp && !exprp->isSoft() && !exprp->isDisableSoft()
                           && exprp->exprp()->isPure()
                           && !exprp->exprp()->exists([](const AstNode* subp) {
                                  return VN_IS(subp, Dist) || VN_IS(subp, NodeFTaskRef)
                                         || VN_IS(subp, MemberRef);
                              })
                           && !exprp->exprp()->exists([&](const AstCMethodHard* methodp) {
                                  const AstVarRef* const refp = VN_CAST(methodp->fromp(), VarRef);
                                  return methodp->method() == VCMethod::DYN_SIZE && refp
                                         && refp->varp() == basep->varp();
                              })) {
                    if (!exprp->exprp()->exists(
                            [&](const AstVarRef* refp) { return refp->varp() == indexp; })) {
                        // This hard predicate is required once whenever the loop is nonempty.
                        if (indexed) bodyp = AstNode::addNextNull(bodyp, exprp->cloneTree(false));
                        continue;
                    }
                    FileLine* const fl = itemp->fileline();
                    const auto symbolicIndex = [&]() {
                        AstCMethodHard* const idxp = new AstCMethodHard{
                            fl, new AstConst{fl, 0}, VCMethod::RANDOMIZER_BOUND_INDEX};
                        idxp->dtypep(indexp->dtypep());
                        idxp->user1(true);
                        return idxp;
                    };
                    AstConstraintExpr* const projectedp = exprp->cloneTree(false);
                    projectedp->exprp()->foreach([&](AstVarRef* refp) {
                        if (refp->varp() != indexp) return;
                        for (AstNode* parentp = refp->aboveLoopp(); parentp;
                             parentp = parentp->aboveLoopp()) {
                            parentp->user1(true);
                            if (parentp == projectedp) break;
                        }
                        refp->replaceWith(symbolicIndex());
                        pushDeletep(refp);
                    });
                    AstNodeExpr* const predicatep = projectedp->exprp()->unlinkFrBack();
                    pushDeletep(projectedp);
                    predicatep->foreach([&](AstCMethodHard* methodp) {
                        if (methodp->method() == VCMethod::DYN_SIZE) extents.insert(methodp);
                    });
                    AstCMethodHard* const sizep
                        = new AstCMethodHard{fl, basep->cloneTree(false), VCMethod::DYN_SIZE};
                    sizep->dtypep(basep->findIntDType());
                    sizep->user1(true);
                    extents.insert(sizep);
                    AstNodeExpr* const boundp = new AstLt{fl, symbolicIndex(), sizep};
                    boundp->user1(true);
                    AstNodeExpr* const valuep = new AstLogIf{fl, boundp, predicatep};
                    valuep->user1(true);
                    AstCMethodHard* const termp
                        = new AstCMethodHard{fl, valuep, VCMethod::RANDOMIZER_BOUND_EACH};
                    termp->dtypeSetBit();
                    termp->user1(true);
                    AstConstraintExpr* const universalp = new AstConstraintExpr{fl, termp};
                    universalp->user1(true);
                    bodyp = AstNode::addNextNull(bodyp, universalp);
                }
            }
            pushDeletep(scratchp);
            if (!bodyp) continue;
            FileLine* const fl = loopp->fileline();
            {
                AstCMethodHard* const extentp
                    = new AstCMethodHard{fl, basep->cloneTree(false), VCMethod::DYN_SIZE};
                extentp->dtypep(basep->findIntDType());
                extentp->user1(true);
                extents.insert(extentp);
                AstNodeExpr* const livep = new AstNeq{fl, extentp, new AstConst{fl, 0}};
                livep->user1(true);
                AstConstraintIf* const ifp
                    = new AstConstraintIf{fl, livep, VN_AS(bodyp, NodeConstraintItem), nullptr};
                ifp->user1(true);
                loopp->addNextHere(ifp);
            }
            if (!loopp->bodyp()) pushDeletep(loopp->unlinkFrBack());
        }
    }

    AstNodeExpr* lowerStdRandomizeWith(AstNodeFTaskRef* nodep, AstFunc* randomizeFuncp,
                                       AstNode* capturedTreep, AstVar* stdrandp,
                                       AstNodeStmt* basicStmtsp) override {
        FileLine* const fl = nodep->fileline();
        AstNodeModule* const modp = VN_AS(stdrandp->user2p(), NodeModule);
        AstBegin* const holderp = SmtUtil::newItemsHolderp(fl, capturedTreep);
        std::set<AstCMethodHard*> extents;
        liftInvariantSizes(holderp, extents);
        RowArrays rows;
        VInsertionSet<AstVar*> arrays;
        std::map<AstVar*, AstNodeStmt*> resizes;
        holderp->foreach([&](AstConstraintExpr* exprp) {
            if (exprp->isDisableSoft()) return;
            for (AstNode* itemp = exprp->aboveLoopp(); itemp != holderp;
                 itemp = itemp->aboveLoopp()) {
                const AstConstraintIf* const ifp = VN_CAST(itemp, ConstraintIf);
                if (!ifp || !ifp->condp()->exists([](AstCMethodHard* methodp) {
                        if (methodp->method() != VCMethod::DYN_SIZE) return false;
                        const AstVarRef* const refp = VN_CAST(methodp->fromp(), VarRef);
                        return refp && refp->varp()->isStdRandomizeArg();
                    }))
                    continue;
                guardScopePredicate(exprp->exprp());
                break;
            }
        });
        std::vector<AstCMethodHard*> sizeMethods;
        std::map<AstVar*, ScopeSizeRules> sizeRules;
        holderp->foreach([&](AstCMethodHard* methodp) {
            if (methodp->method() != VCMethod::DYN_SIZE || SmtUtil::isSolveBeforeItem(methodp)) {
                return;
            }
            std::vector<AstNodeExpr*> indices;
            if (AstNodeExpr* const rowp
                = SmtUtil::rowBasep(m_modeVars.varNames, methodp, &indices, true)) {
                if (const AstVarRef* const rootp = VN_CAST(rowp, VarRef)) {
                    if (rootp->varp()->isStdRandomizeArg())
                        recordRowArray(rows, rowp, indices.size());
                }
            }
            const AstVarRef* const refp = VN_CAST(methodp->fromp(), VarRef);
            if (!refp || !refp->varp()->isStdRandomizeArg()) return;
            if (extents.count(methodp)) {
                sizeMethods.push_back(methodp);
                return;
            }
            ScopeSizeUse use;
            AstVar* const arrayp = refp->varp();
            // A disable directive names a size but does not choose that size.
            if (const auto* const itemp = VN_CAST(methodp->backp(), ConstraintExpr)) {
                if (itemp->isDisableSoft()) {
                    sizeMethods.push_back(methodp);
                    return;
                }
            }
            ScopeSizeRules& rules = sizeRules[arrayp];
            if (scopeSizeUse(methodp, holderp, arrayp, use)) {
                rules.unconditional
                    |= use.guards.empty() && !use.soft && !use.iterated && !use.selectorp;
                // A direct equality to state determines this size before any
                // foreach expands. Later loop constraints still validate it.
                if (use.guards.empty() && !use.iterated && !use.soft && !use.selectorp) {
                    if (const AstEq* const eqp = VN_CAST(methodp->aboveLoopp(), Eq)) {
                        if (VN_IS(eqp->aboveLoopp(), ConstraintExpr)) {
                            AstNodeExpr* const valuep
                                = eqp->lhsp() == methodp ? eqp->rhsp() : eqp->lhsp();
                            rules.fixedBeforeLoops |= !valuep->user1() && valuep->isPure();
                        }
                    }
                }
                rules.uses.push_back(std::move(use));
            } else if (scopeSizeIsIterative(methodp, arrayp, holderp)) {
                return;
            } else {
                rules.uncertain = true;
            }
            sizeMethods.push_back(methodp);
        });
        std::map<AstCMethodHard*, AstVarRef*> sizeRefs;
        AstNodeStmt* priorSetupp = nullptr;
        for (AstCMethodHard* const methodp : sizeMethods) {
            AstVar* const arrayp = VN_AS(methodp->fromp(), VarRef)->varp();
            const auto it = sizeRules.find(arrayp);
            if (it == sizeRules.end()) continue;
            const ScopeSizeRules& rules = it->second;
            if (rules.unconditional || (!rules.uncertain && !rules.uses.empty()))
                arrays.insert(arrayp);
        }
        for (AstVar* const arrayp : arrays) {
            AstVar* const sizep = new AstVar{fl, VVarType::BLOCKTEMP,
                                             SmtUtil::sizeVarName(m_modeVars.varNames, arrayp),
                                             arrayp->findIntDType()};
            // The solver chooses this size as part of the scope-randomized argument.
            sizep->setStdRandomizeArg();
            sizep->funcLocal(true);
            sizep->user2p(modp);
            randomizeFuncp->addDeclsp(sizep);
            arrayp->user4p(sizep);
            holderp->addDeclsp(sizeDomainConstraint(fl, sizep, arrayp->dtypep()));
            AstCMethodHard* const resizep = new AstCMethodHard{
                fl, new AstVarRef{fl, arrayp, VAccess::READWRITE}, VCMethod::DYN_RESIZE,
                new AstVarRef{fl, sizep, VAccess::READ}};
            resizep->dtypeSetVoid();
            resizes.emplace(arrayp, resizep->makeStmt());
        }
        for (AstCMethodHard* const methodp : sizeMethods) {
            AstVar* const arrayp = VN_AS(methodp->fromp(), VarRef)->varp();
            if (!arrays.exists(arrayp)) {
                if (extents.count(methodp)) methodp->user1(false);
                continue;
            }
            AstVarRef* const refp = newSizeRef(fl, phaseSizeVar(arrayp));
            sizeRefs.emplace(methodp, refp);
            methodp->replaceWith(refp);
            pushDeletep(methodp);
        }

        // Build every activation predicate before annotating its original operands.
        // Another array can use the same size in its guard.
        std::vector<std::pair<AstVarRef*, AstNodeExpr*>> activations;
        for (AstVar* const arrayp : arrays) {
            const ScopeSizeRules& rules = sizeRules.at(arrayp);
            if (rules.unconditional) continue;
            AstVar* const sizep = phaseSizeVar(arrayp);
            AstVar* const oldp = new AstVar{fl, VVarType::BLOCKTEMP,
                                            m_uniqueNames.get("__Vprior_size"), sizep->dtypep()};
            oldp->funcLocal(true);
            randomizeFuncp->addDeclsp(oldp);
            AstCMethodHard* const lengthp = new AstCMethodHard{
                fl, new AstVarRef{fl, arrayp, VAccess::READ}, VCMethod::DYN_SIZE};
            lengthp->dtypep(sizep->dtypep());
            randomizeFuncp->addStmtsp(
                new AstAssign{fl, new AstVarRef{fl, oldp, VAccess::WRITE}, lengthp});
            AstCStmt* const priorp = new AstCStmt{fl};
            priorp->add(new AstVarRef{fl, stdrandp, VAccess::READWRITE});
            priorp->add(".priorScopeSize(\"" + sizep->name() + "\", ");
            priorp->add(new AstVarRef{fl, oldp, VAccess::READ});
            priorp->add(");");
            priorSetupp = AstNode::addNextNull(priorSetupp, priorp);
            for (const ScopeSizeUse& use : rules.uses) {
                AstNodeExpr* pathp = nullptr;
                const auto mark = [](AstNodeExpr* nodep) {
                    nodep->user1(true);
                    return nodep;
                };
                if (use.selectorp) {
                    const auto branchp = [&](AstNode* itemp) -> AstNodeExpr* {
                        AstNodeExpr* valuep = nullptr;
                        for (; itemp; itemp = itemp->nextp()) {
                            AstNodeExpr* termp
                                = VN_AS(itemp, ConstraintExpr)->exprp()->cloneTree(false);
                            if (termp->width() != 1) termp = mark(new AstRedOr{fl, termp});
                            valuep = valuep ? mark(new AstLogAnd{fl, valuep, termp}) : termp;
                        }
                        return valuep ? valuep : new AstConst{fl, AstConst::BitTrue{}};
                    };
                    // A size used only to select a branch may keep its old value
                    // whenever that branch satisfies the other chosen values.
                    AstNodeExpr* const originalp = mark(new AstCond{
                        fl, use.selectorp->condp()->cloneTree(false),
                        branchp(use.selectorp->thensp()), branchp(use.selectorp->elsesp())});
                    originalp->foreach([&](AstVarRef* refp) {
                        if (refp->varp() != sizep) return;
                        refp->varp(oldp);
                        refp->user1(false);
                    });
                    pathp = mark(new AstLogNot{fl, originalp});
                }
                for (const auto& guard : use.guards) {
                    AstNodeExpr* termp = guard.first->cloneTree(false);
                    if (guard.second) {
                        AstNodeExpr* const invertp = new AstLogNot{fl, termp};
                        invertp->user1(termp->user1());
                        termp = invertp;
                    }
                    if (pathp) {
                        AstNodeExpr* const bothp = new AstCond{
                            fl, termp, pathp, new AstConst{fl, AstConst::BitFalse{}}};
                        bothp->user1(termp->user1() || pathp->user1());
                        termp = bothp;
                    }
                    pathp = termp;
                }
                if (!pathp) pathp = new AstConst{fl, AstConst::BitTrue{}};
                activations.emplace_back(sizeRefs.at(use.sitep), pathp);
            }
        }
        for (const auto& activation : activations) {
            AstVarRef* const refp = activation.first;
            VNRelinker handle;
            refp->unlinkFrBack(&handle);
            AstCMethodHard* const trackedp
                = new AstCMethodHard{fl, refp, VCMethod::RANDOMIZER_SIZE_USE, activation.second};
            trackedp->dtypep(refp->dtypep());
            trackedp->user1(true);
            handle.relink(trackedp);
        }

        lowerDistConstraints(randomizeFuncp, VN_AS(holderp->declsp(), NodeConstraintItem),
                             nullptr);
        AstBegin* const setupBlockp = new AstBegin{fl, "__Vsetup_constraints", holderp, true};
        randomizeFuncp->addStmtsp(implementConstraintsClearAll(fl, stdrandp));
        if (!arrays.empty() || rows.depth) {
            randomizeFuncp->addStmtsp(newSizePhasep(stdrandp, arrays, rows));
        } else if (basicStmtsp) {
            randomizeFuncp->addStmtsp(basicStmtsp);
        }
        randomizeFuncp->addStmtsp(setupBlockp);
        expandUniqueElementList(holderp->declsp());
        if (rows.depth) addShapeDomain(holderp->declsp(), stdrandp);
        ConstraintExprVisitor{m_modeVars.varNames,
                              m_needOrder,
                              m_hiddenFunctions,
                              m_guardedSizeVars,
                              nullptr,
                              m_memberMap,
                              holderp->declsp(),
                              setupBlockp,
                              stdrandp,
                              nullptr,
                              m_writtenVars,
                              &m_uniqueConstraintId,
                              m_uniqueNames,
                              nullptr,
                              &arrays};
        SmtUtil::replaceWithLowered(holderp);
        if (priorSetupp) setupBlockp->addStmtsp(priorSetupp);

        AstCExpr* const solverCallp = new AstCExpr{fl};
        solverCallp->dtypeSetBit();
        solverCallp->add(new AstVarRef{fl, stdrandp, VAccess::READWRITE});
        solverCallp->add(".next()");
        if (arrays.empty() && !rows.depth) return solverCallp;

        // IEEE 1800-2023 18.5.7.2: the element solve sees the selected sizes.
        AstVar* const okp = addSizeSolvep(fl, randomizeFuncp, solverCallp->cloneTree(false));
        const auto prune = [&](AstBegin* blockp, const VInsertionSet<AstVar*>& pending) {
            // Iterative constraints expand over the final bounds, not the pre-call contents.
            blockp->foreach([&](AstForeach* loopp) {
                const AstVarRef* const refp = VN_CAST(loopp->headerp()->fromp(), VarRef);
                if (refp && pending.exists(refp->varp())) pushDeletep(loopp->unlinkFrBack());
            });
        };
        AstIf* ifp = new AstIf{fl, new AstVarRef{fl, okp, VAccess::READ}, nullptr};
        VInsertionSet<AstVar*> materialized;
        while (materialized.size() < arrays.size()) {
            VInsertionSet<AstVar*> pending, ready;
            for (AstVar* const arrayp : arrays) {
                if (materialized.exists(arrayp)) continue;
                pending.insert(arrayp);
                bool waits = false;
                for (const ScopeSizeUse& use : sizeRules.at(arrayp).uses) {
                    for (AstVar* const boundp : use.bounds) {
                        waits |= arrays.exists(boundp) && !materialized.exists(boundp);
                    }
                }
                if (!waits || sizeRules.at(arrayp).fixedBeforeLoops) ready.insert(arrayp);
            }
            if (ready.empty()) ready = pending;
            if (!materialized.empty()) {
                AstBegin* const stagep = setupBlockp->cloneTree(false);
                stagep->name(m_uniqueNames.get("__Vsize_stage"));
                prune(stagep, pending);
                ifp->addThensp(implementConstraintsClearAll(fl, stdrandp));
                ifp->addThensp(newSizePhasep(stdrandp, pending));
                ifp->addThensp(stagep);
                for (AstVar* const arrayp : materialized) {
                    ifp->addThensp(newPinSizeVariable(fl, arrayp, stdrandp));
                }
                ifp->addThensp(new AstAssign{fl, new AstVarRef{fl, okp, VAccess::WRITE},
                                             solverCallp->cloneTree(false)});
                randomizeFuncp->addStmtsp(ifp);
                ifp = new AstIf{fl, new AstVarRef{fl, okp, VAccess::READ}, nullptr};
            }
            for (AstVar* const arrayp : ready) {
                ifp->addThensp(resizes.at(arrayp));
                materialized.insert(arrayp);
            }
        }
        if (rows.depth) {
            randomizeFuncp->addStmtsp(ifp);
            AstBegin* const rowSetupp = setupBlockp->cloneTree(false);
            rowSetupp->name(m_uniqueNames.get("__Vrow_setup"));
            ifp->addThensp(
                newRowSizeSolve(fl, rows.depth, stdrandp, stdrandp, okp, {}, arrays, rowSetupp));
            ifp = new AstIf{fl, new AstVarRef{fl, okp, VAccess::READ}};
        }
        if (basicStmtsp) ifp->addThensp(basicStmtsp);
        AstBegin* const finalSetupp = setupBlockp->cloneTree(false);
        finalSetupp->name(m_uniqueNames.get("__Velement_setup"));
        ifp->addThensp(newElementSetupp(fl, stdrandp, implementConstraintsClearAll(fl, stdrandp),
                                        finalSetupp, arrays));
        prune(setupBlockp, arrays);
        ifp->addThensp(new AstAssign{fl, new AstVarRef{fl, okp, VAccess::WRITE}, solverCallp});
        randomizeFuncp->addStmtsp(ifp);
        randomizeFuncp->addStmtsp(newSizePhasep(stdrandp));
        return new AstVarRef{fl, okp, VAccess::READ};
    }
    AstNodeExpr* lowerCheckOnly(AstClass* classp, AstFunc* funcp) override {
        FileLine* const fl = classp->fileline();
        AstVar* const classGenp = SmtUtil::getRandomGenerator(classp);
        if (!classGenp) return new AstConst{fl, AstConst::WidthedValue{}, 32, 1};
        AstNodeModule* const genModp = VN_AS(classGenp->user2p(), NodeModule);
        funcp->addStmtsp(implementConstraintsClear(fl, classGenp));
        AstTask* const setupAllTaskp = SmtUtil::getCreateConstraintSetupFunc(classp, m_memberMap);
        funcp->addStmtsp((new AstTaskRef{fl, setupAllTaskp})->makeStmt());
        AstCExpr* const solverCallp = new AstCExpr{fl};
        solverCallp->dtypeSetBit();
        solverCallp->add(new AstVarRef{fl, genModp, classGenp, VAccess::READWRITE});
        solverCallp->add(".next_check_only(__Vm_rng)");
        classp->needRNG(true);
        return solverCallp;
    }
};

//######################################################################
// V3SolverSmt class functions

std::unique_ptr<V3SolverLowering> V3SolverSmt::newLowering(VMemberMap& memberMap,
                                                           V3UniqueNames& uniqueNames,
                                                           const RandModeVars& modeVars,
                                                           VNDeleter& deleter) const {
    return std::unique_ptr<V3SolverLowering>{
        new SolverSmtLowering{memberMap, uniqueNames, modeVars, deleter}};
}

std::vector<std::string> V3SolverSmt::runtimeCFlags() const {
    std::vector<std::string> cflags;
    const std::string solver = V3Options::getenvVERILATOR_SOLVER();
    if (solver != "") {
        cflags.emplace_back("-DVM_SOLVER_DEFAULT='\"" + V3OutFormatter::quoteNameControls(solver)
                            + "\"'");
    }
    const std::string sampler = V3Options::getenvVERILATOR_RAND_SAMPLER();
    if (sampler != "") {
        cflags.emplace_back("-DVM_RAND_SAMPLER_DEFAULT='\""
                            + V3OutFormatter::quoteNameControls(sampler) + "\"'");
    }
    return cflags;
}

std::string V3SolverSmt::enumDomain(AstEnumDType* enumDtp) const {
    std::string predicate = "(or";
    for (AstEnumItem* const itemp : enumDtp->originalOrThisDTypep()->itemspList()) {
        const V3Number& num = VN_AS(itemp->valuep(), Const)->num();
        predicate += " (= __Venum #b";
        for (int bit = enumDtp->width() - 1; bit >= 0; --bit) {
            predicate += num.bitIs1(bit) ? '1' : '0';
        }
        predicate += ')';
    }
    predicate += ')';
    return predicate;
}
