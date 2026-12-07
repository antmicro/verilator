// -*- mode: C++; c-file-style: "cc-mode" -*-
//*************************************************************************
//
// Code available from: https://verilator.org
//
// This program is free software; you can redistribute it and/or modify it
// under the terms of either the GNU Lesser General Public License Version 3
// or the Perl Artistic License Version 2.0.
// SPDX-FileCopyrightText: 2001-2026 Wilson Snyder
// SPDX-License-Identifier: LGPL-3.0-only OR Artistic-2.0
//
//*************************************************************************
///
/// \file
/// \brief Verilated randomization header
///
/// This file is included automatically by Verilator in some of the C++ files
/// it generates if randomization features are used.
///
/// This file is not part of the Verilated public-facing API.
/// It is only for internal use.
///
/// See the internals documentation docs/internals.rst for details.
///
//*************************************************************************
#ifndef VERILATOR_VERILATED_RANDOM_H_
#define VERILATOR_VERILATED_RANDOM_H_

#include "verilated.h"

#include <algorithm>
#include <array>
#include <functional>
#include <initializer_list>
#include <iomanip>
#include <iostream>
#include <iterator>
#include <ostream>
#include <set>
#include <sstream>
#include <unordered_map>
#include <unordered_set>

//=============================================================================

// Keep original array storage alive during a solve. A size-phase shrink can
// otherwise destroy a referenced element before the element phase reports UNSAT.
class VlRandArraySnapshot final {
    template <typename T>
    static void apply(T& dst, const T& src) {
        dst = src;
    }
    template <typename T, size_t N>
    static void apply(VlUnpacked<T, N>& dst, const VlUnpacked<T, N>& src) {
        for (size_t i = 0; i < N; ++i) apply(dst[i], src[i]);
    }
    template <typename T, size_t N>
    static void apply(VlQueue<T, N>& dst, const VlQueue<T, N>& src) {
        dst.resize(src.size());
        for (int i = 0; i < src.size(); ++i) apply(dst.atWrite(i), src.at(i));
    }
    template <typename K, typename T, typename T_Compare>
    static void apply(VlAssocArray<K, T, T_Compare>& dst,
                      const VlAssocArray<K, T, T_Compare>& src) {
        for (auto it = dst.begin(); it != dst.end();) {
            const auto curr = it++;
            if (!src.exists(curr->first)) dst.erase(curr->first);
        }
        for (const auto& entry : src) apply(dst.atWrite(entry.first), entry.second);
    }
    struct Entry VL_NOT_FINAL {
        // Another array can drop the last HDL handle to this member's owner during commit.
        const VlClassRef<VlClass> m_owner;
        explicit Entry(VlClass* ownerp)
            : m_owner{ownerp} {}
        virtual ~Entry() = default;
        virtual void finish(bool success) = 0;
    };
    template <typename T>
    struct Array final : Entry {
        T& m_live;  // Array to restore if randomization fails
        T m_original;
        Array(VlClass* ownerp, T& live)
            : Entry{ownerp}
            , m_live{live}
            , m_original{std::move(live)} {
            m_live = m_original;
        }
        void finish(bool success) override {
            if (success) apply(m_original, m_live);
            m_live = std::move(m_original);
        }
    };
    std::unordered_map<const void*, std::unique_ptr<Entry>> m_entries;

public:
    template <typename T>
    void save(VlClass* ownerp, T& live) {
        auto& entry = m_entries[std::addressof(live)];
        if (!entry) entry.reset(new Array<T>{ownerp, live});
    }
    void finish(bool success) {
        for (const auto& entry : m_entries) entry.second->finish(success);
        m_entries.clear();
    }
};

// VlRandomExpr and subclasses represent expressions for the constraint solver.
class ArrayInfo final {
public:
    const std::string
        m_name;  // Name of the array variable, including index notation (e.g., arr[2][1])
    void* const m_datap;  // Reference to the array variable data
    const int m_index;  // Flattened (1D) index of the array element
    const std::vector<IData> m_indices;  // Multi-dimensional indices of the array element
    const std::vector<size_t> m_idxWidths;  // Multi-dimensional indices' bit widths

    ArrayInfo(const std::string& name, void* datap, int index, const std::vector<IData>& indices,
              const std::vector<size_t>& idxWidths)
        : m_name{name}
        , m_datap{datap}
        , m_index{index}
        , m_indices{indices}
        , m_idxWidths{idxWidths} {}
};
using ArrayInfoMap = std::map<std::string, std::shared_ptr<const ArrayInfo>>;

class VlRandomVar VL_NOT_FINAL {
    std::string m_name;  // Variable name
    void* const m_datap;  // Reference to variable data
    const int m_width;  // Variable width in bits
    const int m_dimension;  //Variable dimension, default is 0
    const std::uint32_t m_randModeIdx;  // rand_mode index

public:
    VlRandomVar(const std::string& name, int width, void* datap, int dimension,
                std::uint32_t randModeIdx)
        : m_name{name}
        , m_datap{datap}
        , m_width{width}
        , m_dimension{dimension}
        , m_randModeIdx{randModeIdx} {}
    virtual ~VlRandomVar() = default;
    std::string name() const { return m_name; }
    int width() const { return m_width; }
    int dimension() const { return m_dimension; }
    void* storagep() const { return m_datap; }  // Identity of the scalar or whole container
    virtual void* datap(int /*idx*/) const { return m_datap; }
    std::uint32_t randModeIdx() const { return m_randModeIdx; }
    bool randModeIdxNone() const { return randModeIdx() == std::numeric_limits<unsigned>::max(); }
    void set(const std::string& idx, const std::string& val) const;
    virtual int emitElements(std::ostream& os, const ArrayInfoMap&) const {
        emitGetValue(os);
        return 1;
    }
    virtual void emitGetValue(std::ostream& s) const;
    virtual void emitExtract(std::ostream& s, int i) const;
    virtual void emitType(std::ostream& s) const;
    // Emit the expression referring to element j as a whole (the full var
    // for scalars, "(select arr idx...)" for array element j). Used by BSAT
    // to query/re-assert one whole element's value, not a single bit.
    virtual void emitElement(std::ostream& s, int j) const;
    // Emit the current runtime value as an SMT bit-vector literal (#b...).
    // Used by randomize(null) to pin a var to its existing value.
    virtual void emitConcreteValue(std::ostream& s) const { emitConcreteValue(s, 0); }
    void emitConcreteValue(std::ostream& s, int index) const;
    static void emitBits(std::ostream& s, int width, const void* datap);
    static void setBits(int width, void* datap, const std::string& value);
    virtual int totalWidth() const;
    mutable std::shared_ptr<const ArrayInfoMap> m_arrVarsRefp;
    void setArrayInfo(const std::shared_ptr<const ArrayInfoMap>& arrVarsRefp) const {
        m_arrVarsRefp = arrVarsRefp;
    }
    mutable std::map<std::string, int> count_cache;
    void clearCountCache() const { count_cache.clear(); }
    int countMatchingElements(const ArrayInfoMap& arr_vars, const std::string& base_name) const {
        if (VL_LIKELY(count_cache.find(base_name) != count_cache.end()))
            return count_cache[base_name];
        int count = 0;
        for (int index = 0; arr_vars.find(base_name + std::to_string(index)) != arr_vars.end();
             ++index) {
            ++count;
        }
        count_cache[base_name] = count;
        return count;
    }
    bool hasMatchingElements(const ArrayInfoMap& arr_vars, const std::string& base_name) const {
        return arr_vars.find(base_name + "0") != arr_vars.end();
    }
};
template <typename Array>
const auto& vlRandAssocDefault(const Array& array, const char* filename, int lineno) {
    if (!array.hasExplicitDefault()) {
        VL_WARN_MT(filename, lineno, "",
                   "Reading a nonexistent associative array entry"
                   " (IEEE 1800-2023 7.8.6)");
    }
    return array.atDefault();
}

// A symbolic lookup ranges over the keys that exist, and reads the native default
// elsewhere. The default may itself be an associative array.
struct VlRandAssocIndex final {
    std::string term;
    int width;
};

template <typename Key>
struct VlRandAssocKnownIndex final {
    Key value;
};
template <typename Key>
VlRandAssocKnownIndex<Key> vlRandAssocKnownIndex(const Key& key) {
    return {key};
}

// SMT key width per associative-array level (string = 128, integral = 8 * sizeof).
template <typename T>
struct VlRandomAssocKeyWidths final {
    static void push(std::vector<size_t>&) {}
};
template <typename T_Key, typename T_Value, typename T_Compare>
struct VlRandomAssocKeyWidths<VlAssocArray<T_Key, T_Value, T_Compare>> final {
    static void push(std::vector<size_t>& widths) {
        widths.push_back(std::is_same<T_Key, std::string>::value ? 128 : sizeof(T_Key) * 8);
        VlRandomAssocKeyWidths<T_Value>::push(widths);
    }
};
template <typename T>
class VlRandomArrayVarTemplate final : public VlRandomVar {
    // Static key widths per level for the empty-array declaration fallback
    const std::vector<size_t> m_fallbackIdxWidths;

public:
    VlRandomArrayVarTemplate(const std::string& name, int width, void* datap, int dimension,
                             std::uint32_t randModeIdx, const std::vector<size_t>& idxWidths = {})
        : VlRandomVar{name, width, datap, dimension, randModeIdx}
        , m_fallbackIdxWidths{idxWidths} {}
    void* datap(int idx) const override {
        const std::string indexed_name = name() + std::to_string(idx);
        const auto it = m_arrVarsRefp->find(indexed_name);
        if (VL_LIKELY(it != m_arrVarsRefp->end())) return it->second->m_datap;
        VL_FATAL_MT(__FILE__, __LINE__, "randomize", "indexed_name not found in m_arr_vars");
        return nullptr;  // LCOV_EXCL_BR_LINE
    }
    void emitHexs(std::ostream& s, const std::vector<IData>& indices, const size_t bit_width,
                  size_t idx) const {
        for (int j = bit_width - 4; j >= 0; j -= 4) {
            s << "0123456789abcdef"[(indices[idx] >> j) & 0xf];
        }
    }
    void emitSelect(std::ostream& s, const std::vector<IData>& indices,
                    const std::vector<size_t>& idxWidths) const {
        const size_t num_indices = idxWidths.size();
        size_t wide_size = 0;

        for (size_t idx = 0; idx < num_indices; ++idx) s << "(select ";
        s << name();

        for (size_t idx = 0; idx < num_indices; ++idx) {
            const size_t bit_width = idxWidths[idx];
            s << " #x";

            const size_t emit_count = (bit_width > 32) ? (idxWidths[idx] / 32) : 1;

            for (size_t i = 0; i < emit_count; ++i) {
                emitHexs(s, indices, (bit_width > 32) ? 32 : bit_width, wide_size + i);
            }

            wide_size += (idxWidths[idx] > 32) ? (idxWidths[idx] / 32) : 1;
            s << ")";
        }
    }
    int emitElements(std::ostream& s, const ArrayInfoMap& elements) const override {
        // A generator copy may share the variable descriptor while using a different
        // array table. Enumerate the elements registered in this particular table.
        const std::string base = name();
        for (int i = 0;; ++i) {
            const auto it = elements.find(base + std::to_string(i));
            if (it == elements.end()) return i;
            emitSelect(s, it->second->m_indices, it->second->m_idxWidths);
        }
    }
    void emitGetValue(std::ostream& s) const override { emitElements(s, *m_arrVarsRefp); }
    void emitType(std::ostream& s) const override {
        const std::string indexed_name = name() + std::to_string(0);
        const auto it = m_arrVarsRefp->find(indexed_name);
        if (it != m_arrVarsRefp->end()) {
            const std::vector<size_t>& idxWidths = it->second->m_idxWidths;
            if (dimension() > 0) {
                for (int i = 0; i < dimension(); ++i) {
                    s << "(Array (_ BitVec " << idxWidths[i] << ") ";
                }
                s << "(_ BitVec " << width() << ")";
                for (int i = 0; i < dimension(); ++i) s << ")";
            }
        } else {
            if (dimension() > 0) {
                // Empty array: declare from the static key widths, not a 32-bit default.
                for (int i = 0; i < dimension(); ++i) {
                    const size_t idxWidth = i < static_cast<int>(m_fallbackIdxWidths.size())
                                                ? m_fallbackIdxWidths[i]
                                                : 32;
                    s << "(Array (_ BitVec " << idxWidth << ") ";
                }
                s << "(_ BitVec " << width() << ")";
                for (int i = 0; i < dimension(); ++i) s << ")";
            } else {
                VL_FATAL_MT(__FILE__, __LINE__, "randomize",
                            "indexed_name not found in m_arr_vars");
            }
        }
    }
    int totalWidth() const override {
        const int elementCounts = countMatchingElements(*m_arrVarsRefp, name());
        return width() * elementCounts;
    }
    void emitElement(std::ostream& s, int j) const override {
        const std::string indexed_name = name() + std::to_string(j);
        const auto it = m_arrVarsRefp->find(indexed_name);
        // Callers take j from totalWidth(), which counts these same keys, so the element
        // should always be there
        if (VL_UNCOVERABLE(it == m_arrVarsRefp->end())) {
            // LCOV_EXCL_START
            VL_FATAL_MT(__FILE__, __LINE__, "randomize", "indexed_name not found in m_arr_vars");
            return;
            // LCOV_EXCL_STOP
        }
        s << ' ';
        emitSelect(s, it->second->m_indices, it->second->m_idxWidths);
    }  // LCOV_EXCL_BR_LINE
    void emitExtract(std::ostream& s, int i) const override {
        const int j = i / width();
        i = i % width();
        s << " ((_ extract " << i << ' ' << i << ')';
        const std::string indexed_name = name() + std::to_string(j);
        const auto it = m_arrVarsRefp->find(indexed_name);
        if (it != m_arrVarsRefp->end()) {
            const std::vector<IData>& indices = it->second->m_indices;
            const std::vector<size_t>& idxWidths = it->second->m_idxWidths;
            emitSelect(s, indices, idxWidths);
        } else {
            VL_FATAL_MT(__FILE__, __LINE__, "randomize", "indexed_name not found in m_arr_vars");
        }
        s << ')';
    }
};

class VlSolverSession;

// Keep each live receiver in its typed queue and visit its outgoing rand handles once.
class VlRandReceiverWalk final {
    struct Entry final {
        size_t type;
        size_t slot;
        const void* objectp;
    };
    std::set<const void*> m_seen;
    std::vector<Entry> m_pending;
    std::vector<Entry> m_order;

public:
    template <typename T>
    void add(size_t type, VlQueue<VlClassRef<T>>& queue, const VlClassRef<T>& receiver) {
        if (!receiver || m_seen.count(receiver.operator->())) return;
        m_pending.push_back({type, static_cast<size_t>(queue.size()), receiver.operator->()});
        queue.push_back(receiver);
    }
    template <typename T, typename Base>
    bool addDerived(size_t type, VlQueue<VlClassRef<T>>& queue, const VlClassRef<Base>& receiver) {
        VlClassRef<T> derived;
        if (!VL_CAST_DYNAMIC(receiver, derived)) return false;
        add(type, queue, derived);
        return true;
    }
    // Visit later-declared handles first. An aliased object takes the priority of
    // the highest-priority path reaching it (IEEE 1800-2017 18.5.14.1).
    bool next() {
        while (!m_pending.empty()) {
            const Entry entry = m_pending.back();
            m_pending.pop_back();
            if (m_seen.insert(entry.objectp).second) {
                m_order.push_back(entry);
                return true;
            }
        }
        return false;
    }
    size_t type() const { return m_order.back().type; }
    size_t slot() const { return m_order.back().slot; }
    bool hasObject() const { return !m_order.empty(); }
    bool hasChild() const { return m_order.size() > 1; }
    void pop() { m_order.pop_back(); }
};

//=============================================================================
// Object holding constraints and variable references.
class VlRandomizer VL_NOT_FINAL {
public:
    struct DistValue final {
        std::string words;  // Unsigned LSW-first words; scalar storage fits in a short string
        int solverBits = 0;  // Nonzero when words holds an SMT expression
        DistValue() = default;
        DistValue(std::string term, int bits)
            : words{std::move(term)}
            , solverBits{bits} {}
        // cppcheck-suppress noExplicitConstructor
        DistValue(QData value) {
            const uint32_t pair[]
                = {static_cast<uint32_t>(value), static_cast<uint32_t>(value >> 32)};
            words.assign(reinterpret_cast<const char*>(pair), sizeof(pair));
        }
        DistValue(size_t count, WDataInP value)
            : words{reinterpret_cast<const char*>(value.datap()), count * sizeof(EData)} {}
    };
    struct DistItem final {
        std::string term;  // May refer to a range offset bound by the solver
        DistValue weight;
        int offsetBits = 0;
        DistValue count{};
        bool whole = false;  // :/ distributes the item's weight over its original size
    };

private:
    // MEMBERS
    std::vector<std::string> m_constraints;  // Solver-dependent hard constraints
    // Solver variables the hard constraints name, flattened in m_constraints order; the
    // string literals of the generated code, so stored without copying
    std::vector<const char*> m_constraintVarNames;
    // Per hard constraint, the end of its names in m_constraintVarNames
    std::vector<size_t> m_constraintVarEnds;
    std::vector<std::string>
        m_constraints_line;  // fileline content of the constraint for unsat constraints
    struct OrderRange final {
        size_t begin = std::string::npos;
        size_t end = 0;
    };
    enum class SoftKind : uint8_t { SOURCE, DIST, SOFT_DIST };
    struct SoftConstraint final {
        std::string term;
        size_t firstVariable;  // Inclusive, or npos for legacy term-only callers
        size_t endVariable;
        OrderRange order;
        SoftKind kind = SoftKind::SOURCE;
        size_t distIndex = std::string::npos;
        std::string activeTerm{};  // A conditionally disabled preference cannot authorize a resize
    };
    std::vector<SoftConstraint> m_softConstraints;
    struct SoftDisable final {
        std::string name;
        std::string sizeName;
        size_t end;  // Only soft constraints declared before the directive
        const void* storagep;
        int width;
        int dimension;
    };
    std::vector<SoftDisable> m_softDisables;
    struct RowOperand final {
        std::string root;
        std::vector<std::string> coordinates;
        bool extentOnly;  // A size() operand names exactly one dimension
    };
    std::map<std::string, RowOperand> m_rowOperands;
    static std::string rowOverlap(const RowOperand& disabled, const RowOperand& referenced);

    void applySoftDisables();
    void discardSoftPrefix(const SoftDisable& disable, size_t end);
    std::vector<DistItem> m_distItems;
    struct DistChoice final {
        size_t end;
        DistValue ticket;
        bool symbolic;
        std::string target;  // Empty for compound expressions
    };
    std::vector<DistChoice> m_distChoices;
    std::string m_softVariables;  // NUL-terminated variable names in constraint order
    size_t m_softVariableBegin = 0;  // First name in the term currently being built
    std::map<std::string, std::string>
        m_varDomains;  // Enum predicates keyed by registered variable
    std::map<std::string, std::shared_ptr<const VlRandomVar>> m_vars;  // Solver-dependent
    // Scratch buffer for randomConstraint(), reused across calls
    std::vector<const VlRandomVar*> m_randomConstraintVars;
    std::set<std::string> m_disabledVars;  // Variables with rand_mode off (skip write-back)
                                           // variables
    std::unordered_map<const void*, std::string> m_objectFieldNames;  // First name for each field
    std::set<std::string> m_objectFields;  // Rebind to the allocated array objects on each solve
    ArrayInfoMap m_arr_vars;  // Tracks each element in array structures for iteration
    // Arrays whose elements must be distinct grouped by unique constraint
    std::map<uint32_t, std::unordered_set<std::string>> m_uniqueArrays;
    const VlQueue<CData>* m_randmodep = nullptr;  // rand_mode state;
    const VlQueue<CData>* m_static_randmodep = nullptr;  // Static rand_mode state (shared)
    std::unordered_set<std::string> m_staticVars;  // Names of static rand vars
    int m_index = 0;  // Internal counter for key generation
    // A class member's history has the same lifetime as its registered storage.
    // Other randc registrations use the generator's local history.
    std::map<std::string, std::set<std::string>*> m_randcMembers;
    std::map<std::string, std::set<std::string>>
        m_randcUsedValues;  // Previously used values per randc var (exclusion-based cycling)
    size_t m_randcConstraintHash = 0;  // Hash of constraints when history was valid
    std::vector<std::pair<std::string, std::string>>
        m_solveBefore;  // Solve-before ordering pairs (beforeVar, afterVar)
    // Definitions are emitted in evaluation order so a function may use a nested call.
    std::vector<std::string> m_functionDefs;
    std::map<std::string, std::vector<std::string>> m_legacyFunctionArgs;
    using VarLevels = std::vector<std::set<std::string>>;
    using UniqueReads = std::map<std::string, std::vector<const std::string*>>;
    // Most constraints use the direct names already saved by hard/soft. Store extra
    // levels only for function calls, dynamically resolved names and guarded softs.
    std::vector<OrderRange> m_hardOrder;
    std::vector<std::pair<unsigned, std::string>> m_reads;  // Flattened in registration order
    std::vector<std::pair<unsigned, std::string>> m_orderNames;
    std::set<size_t> m_legacyHard;
    using OrderNames = std::initializer_list<std::pair<unsigned, const char*>>;
    OrderRange takeOrder(OrderNames names);
    void hardOrder(OrderRange range) {
        m_hardOrder.resize(m_constraints.size() + 1);
        m_hardOrder.back() = range;
    }
    void hardDomain(std::string term, std::initializer_list<const char*> names) {
        const size_t begin = m_reads.size();
        for (const char* name : names) m_reads.emplace_back(0, name);
        hardOrder({begin, m_reads.size()});
        hard(std::move(term), {});
    }
    void legacyVarLevels(const std::string& term, size_t depth, VarLevels& levelsr,
                         bool activeOnly = true) const;
    size_t functionLayers(const UniqueReads& extra, std::vector<std::vector<std::string>>& layersr,
                          std::map<std::string, size_t>& activePhaser) const;
    bool m_checkOnly = false;  // Set for randomize(null)
    // A copied inline generator shares the registered size storage until its solver returns.
    struct RowSize final {
        IData size;
        std::function<void(IData)> resize;
        bool required = false;
    };
    std::map<std::string, std::shared_ptr<RowSize>> m_rowSizes;
    std::map<const void*, std::string> m_rowNames;  // Multiple paths can refer to the same row
    // A row can be named by several active constraints and by several aliases.
    struct SizeActivation final {
        std::string term;  // Symbol in its size solve; materialized constant in later solves
        bool required = false;
        // A soft constraint's operand span identifies it even when a later disable erases it.
        std::vector<std::pair<size_t, std::string>> uses;
    };
    std::map<const void*, SizeActivation> m_rowActivation;
    // Keep the pre-solve size across dimension passes and copies of an inline generator.
    std::shared_ptr<std::map<const void*, IData>> m_priorRowSizes;
    void appendSizeFallbacks(std::vector<std::string>& terms) const;
    struct ScopeSize final {
        SizeActivation activation;
        IData prior = 0;
    };
    std::map<std::string, ScopeSize> m_scopeSizes;
    size_t m_rowDepth = 0;
    std::vector<std::string> m_membershipPredicates;  // Symbolic element tests during sizing
    bool m_quantifiedSize = false;  // A constraint ranges over a future array dimension
    // Future subarray sizes, indexed by the enclosing dimensions before allocation.
    std::map<std::pair<std::string, size_t>, size_t> m_shapeSymbols;
    std::map<std::pair<std::string, size_t>, std::map<std::string, std::string>> m_shapeBindings;
    bool m_sizePhase = false;  // Solving for the array sizes, the arrays have their old sizes
    std::set<std::string> m_sizePhaseVars;  // Arrays being resized in this solve
    bool isFrozenVar(const std::string& name,
                     const VlRandomVar& var) const;  // true if this var is currently frozen
    bool hasFrozenVar() const;  // true if any var is currently rand_mode(0)-frozen

    // PRIVATE METHODS
    void recordObjectFields(const std::string& name);
    void randomConstraint(std::ostream& os, VlRNG& rngr, int bits,
                          const std::vector<std::string>* layerVarsp = nullptr);
    // Fetch the model and write it into the registered variables.
    bool applyModel(VlSolverSession& sess);
    bool parseModel(std::istream& is, size_t requested);
    // Keep each lower 32-bit key word intact and pad to the stored key width.
    static std::string assocStructKeySuffix(const std::vector<size_t>& words, size_t idxWidth) {
        std::ostringstream oss;
        for (size_t i = 0; i < words.size(); ++i) {
            if (i) oss << std::setw(8) << std::setfill('0');
            oss << std::hex << static_cast<int>(words[i]);
        }
        std::string result = oss.str();
        result.insert(result.begin(), int(idxWidth / 4) - result.size(), '0');
        return result;
    }
    // Assert the maximal compatible soft-constraint set onto the open session.
    bool retryDist(VlRNG& rngr, VlSolverSession& sess, size_t index);
    void relaxSoftConstraints(VlRNG& rngr, VlSolverSession& sess,
                              const std::set<std::string>* omitp = nullptr,
                              const std::vector<std::string>* layerp = nullptr,
                              const std::map<std::string, std::string>* solvedp = nullptr);
    // Indices of the "__Va<N>" literals named by (get-unsat-assumptions).
    std::vector<int> readUnsatAssumptions(VlSolverSession& sess);
    void reportUnsatSetup(VlSolverSession& sess, const std::vector<std::string>& uniqueExprs);
    void reportUnsatCore(VlSolverSession& sess);
    bool emitRandcExclusions(VlSolverSession& sess, std::set<std::string>* restartp) const;
    void recordRandcValues(const std::set<std::string>* restartp);
    bool hasRandcHistory() const;
    size_t hashConstraints(const std::vector<std::string>& extras) const;
    bool nextRandomize(VlRNGReseeds& rngr, bool checkOnly);
    // "(distinct ...)" expression per unique-constrained array
    template <typename T_Names>
    std::string uniqueGroupExpr(const T_Names& names,
                                std::vector<const std::string*>* readsp) const;
    std::vector<std::string> buildUniqueExprs(UniqueReads* orderp) const;
    void emitDefines(std::ostream& os) const;
    void emitDeclares(std::ostream& os, bool pinCurrent) const;
    void emitAsserts(std::ostream& os, const std::vector<std::string>& extras, bool named,
                     const std::set<std::string>* omitp = nullptr) const;
    bool nextFlat(VlRNG& rngr, VlSolverSession& sess, const std::vector<std::string>& uniqueExprs);

    // --- UniGen2 (a near-uniform constrained randomization sampler) fields ---
    // Implementation based on the following paper:
    // "On Parallel Scalable Uniform SAT Witness Generation", Chakraborty et al.

    using Witness = std::map<std::string, std::map<int, std::string>>;  // One sampled solution

    // Sample one random solution. False if a sample couldn't be produced
    bool unigen2(VlRNG& rngr, VlSolverSession& sess, const std::vector<std::string>& uniqueExprs);
    // Find out how finely to cut the solution space, and what cell size to accept
    bool estimateParameters(VlSolverSession& sess, VlRNG& rngr);
    // Collect up to `bound` different solutions of whatever is asserted right now.
    // diversifyRngp adds a randomization step that spreads the solutions apart
    int bsat(VlSolverSession& sess, size_t bound, std::vector<Witness>& witnesses,
             VlRNG* diversifyRngp = nullptr);
    // Add `bits` random XOR equations, which cut the solution space into cells holding
    // roughly 1/2**bits of all the solutions
    void unigenXors(std::iostream& os, VlRNG& rngr, int bits);
    // Draw a cell and refill the batch of solutions from it
    bool generateSamples(VlSolverSession& sess, VlRNG& rngr);
    // Copy one solution into the SV variables
    void writeBackWitness(const Witness& witness);

    // UniGen2: sampling state
    struct Unigen2State final {
        std::vector<Witness> loThreshWitnesses;  // Consumable batch of solutions: loThresh random
                                                 // picks out of the cell BSAT enumerated
        std::vector<std::pair<std::string, int>> bsatOrder;  // (var, element) query order
        bool isLargeSpace = false;  // Large solution space (more than 61 * 2^10 solutions)
        // Below properties are what estimateParameters worked out, kept until the constraints
        // change so the expensive search is not repeated on every call.
        bool paramsValid = false;  // Whether the values below are set
        size_t paramHash = 0;  // Constraint set they were computed for
        int hashBits = 0;  // How many XOR equations to cut the space with
        int loThresh = 0;  // Smallest usable cell, and how many samples to take
        int hiThresh = 0;  // First cell size counted as too big
        uint64_t rngReseeds = 0;  // rngr.reseeds() as of the last call
        int lastSuccessI = -1;  // Hash-bit count that worked last time, -1 if none
    };
    Unigen2State m_ug2;

    void solveDiversity(VlRNG& rngr, VlSolverSession& sess);
    void solveDiversityPins(VlRNG& rngr, VlSolverSession& sess);
    void solveDiversityXor(VlRNG& rngr, VlSolverSession& sess);
    // Layers of solve...before variables in dependency order
    bool buildSolveLayers(std::vector<std::vector<std::string>>& layersr);
    const char* flatLogic() const {
        return !m_quantifiedSize && m_membershipPredicates.empty() ? "QF_ABV" : "ABV";
    }
    const char* phasedLogic() const;
    bool nextPhased(VlRNG& rngr, VlSolverSession& sess,
                    const std::vector<std::string>& uniqueExprs, const UniqueReads& extraOrder);
    bool solvePhases(VlRNG& rngr, VlSolverSession& sess,
                     const std::vector<std::vector<std::string>>& layers,
                     const std::vector<std::string>& uniqueExprs, bool& exhaustedr,
                     size_t functionPhases, const std::map<std::string, size_t>& activePhase,
                     std::set<std::string>* restartp);
    bool solvePhaseValues(VlSolverSession& sess, VlRNG& rngr,
                          const std::vector<std::string>& layerVars,
                          std::map<std::string, std::string>& solvedValuesr);
    bool readPhaseValues(VlSolverSession& sess, std::map<std::string, std::string>& solvedValuesr);
    bool parsePhaseValues(std::istream& is, std::map<std::string, std::string>& solvedValuesr);

public:
    // CONSTRUCTORS
    VlRandomizer() = default;
    ~VlRandomizer() = default;

    // METHODS
    // Finds the next solution satisfying the constraints
    bool next(VlRNGReseeds& rngr);
    // Validate the constraints against the current runtime values of every
    // registered rand variable without picking new ones.
    bool next_check_only(VlRNGReseeds& rngr);

    // ---  Process the key for associative array  ---

    // process_key: Handle integral keys (<= 32-bit)
    template <typename T_Key>
    static typename std::enable_if<std::is_integral<T_Key>::value && (sizeof(T_Key) <= 4)>::type
    process_key(const T_Key& key, std::string& indexed_name, std::vector<size_t>& integral_index,
                const std::string& base_name, size_t& idx_width) {
        integral_index.push_back(static_cast<size_t>(key));
        indexed_name
            = base_name + "[" + std::to_string(integral_index[integral_index.size() - 1]) + "]";
        idx_width = sizeof(T_Key) * 8;
    }

    // process_key: Handle integral keys (> 32-bit), split into 2 x 32-bit segments
    template <typename T_Key>
    static typename std::enable_if<std::is_integral<T_Key>::value && (sizeof(T_Key) > 4)>::type
    process_key(const T_Key& key, std::string& indexed_name, std::vector<size_t>& integral_index,
                const std::string& base_name, size_t& idx_width) {
        constexpr size_t segment_bits = 32;
        constexpr T_Key mask = (static_cast<T_Key>(1) << segment_bits) - 1;
        integral_index.push_back(static_cast<size_t>(key >> segment_bits));
        integral_index.push_back(static_cast<size_t>(key & mask));

        std::ostringstream hex_stream;
        hex_stream << std::hex << key;
        std::string index_string = hex_stream.str();
        index_string.erase(0, index_string.find_first_not_of('0'));
        index_string = index_string.empty() ? "0" : index_string;

        indexed_name = base_name + "[" + index_string + "]";

        idx_width = sizeof(T_Key) * 8;
    }

    // process_key: Handle wide keys (VlWide-like), segment is 32-bit per element
    template <typename T_Key>
    static typename std::enable_if<VlIsVlWide<T_Key>::value>::type
    process_key(const T_Key& key, std::string& indexed_name, std::vector<size_t>& integral_index,
                const std::string& base_name, size_t& idx_width) {
        std::ostringstream hex_stream;
        for (size_t i = key.size(); i > 0; --i) {
            const size_t segment_value = key.at(i - 1);
            // Zero padded, so a zero segment is not dropped
            hex_stream << std::hex << std::setw(8) << std::setfill('0') << segment_value;
            integral_index.push_back(segment_value);
        }
        std::string index_string = hex_stream.str();
        index_string.erase(0, index_string.find_first_not_of('0'));
        index_string = index_string.empty() ? "0" : index_string;

        indexed_name = base_name + "[" + index_string + "]";
        idx_width = key.size() * 32;
    }

    // process_key: Handle string key, encoded as 128-bit hex
    template <typename T_Key>
    static typename std::enable_if<std::is_same<T_Key, std::string>::value>::type
    process_key(const T_Key& key, std::string& indexed_name, std::vector<size_t>& integral_index,
                const std::string& base_name, size_t& idx_width) {
        // Convert the input string to its ASCII hexadecimal representation
        std::ostringstream oss;
        for (unsigned char c : key) {
            oss << std::hex << std::setw(2) << std::setfill('0') << static_cast<int>(c);
        }
        std::string hex_str = oss.str();
        // Ensure the hex string is exactly 128 bits (32 hex characters)
        hex_str = hex_str.size() > 32 ? hex_str.substr(0, 32)
                                      : std::string(32 - hex_str.size(), '0') + hex_str;

        // Split the hex string into 4 segments (32-bit per segment)
        integral_index.clear();
        for (size_t i = 0; i < hex_str.size(); i += 8) {
            integral_index.push_back(std::stoul(hex_str.substr(i, 8), nullptr, 16));
        }

        indexed_name = base_name + "["
                       + (hex_str.find_first_not_of('0') == std::string::npos
                              ? "0"
                              : hex_str.substr(hex_str.find_first_not_of('0')))
                       + "]";

        idx_width = 128;
    }

    // process_key: Unsupported key type fallback
    template <typename T_Key>
    static typename std::enable_if<!std::is_integral<T_Key>::value
                                   && !std::is_same<T_Key, std::string>::value
                                   && !VlIsVlWide<T_Key>::value>::type
    process_key(const T_Key& key, std::string& indexed_name, std::vector<size_t>& integral_index,
                const std::string& base_name, size_t& idx_width) {
        VL_FATAL_MT(__FILE__, __LINE__, "randomize",
                    "Unsupported: Only integral and string index of associative array is "
                    "supported currently.");
    }

    template <typename Key>
    static std::string assocStructKeyName(const Key& key) {
        std::string ignored;
        std::vector<size_t> words;
        size_t width = 0;
        process_key(key, ignored, words, "", width);
        return assocStructKeySuffix(words, width);
    }

    // Mark a variable as rand_mode-disabled: solver keeps it in m_vars
    // (so constraints still reference it) but skips write-back after solving.
    void set_var_disabled(const std::string& name) { m_disabledVars.insert(name); }
    // Clear disabled state for a variable
    void clear_var_disabled(const std::string& name) { m_disabledVars.erase(name); }

    // The array slot can be removed or replaced between calls.
    template <typename T>
    void write_object_var(T& field, int width, const std::string& name, int dimensions,
                          uint32_t mode = std::numeric_limits<uint32_t>::max()) {
        write_var(field, width, name.c_str(), dimensions, mode);
        recordObjectFields(name);
    }

    // ---  write_var to register variables  ---
    // Register scalar variable (non-struct, basic type)
    template <typename T>
    typename std::enable_if<!VlContainsCustomStruct<T>::value && !IsVlUnpacked<T>::value,
                            void>::type
    write_var(T& var, int width, const std::string& name, int dimension,
              std::uint32_t randmodeIdx = std::numeric_limits<std::uint32_t>::max()) {
        // A handle in the access path may refer to another object than at the last call
        const auto it = m_vars.find(name);
        if (it != m_vars.end() && it->second->datap(0) == &var) return;
        // TODO: make_unique once VlRandomizer is per-instance not per-ref
        m_vars[name]
            = std::make_shared<const VlRandomVar>(name, width, &var, dimension, randmodeIdx);
    }

    // Register user-defined struct variable by recursively writing members
    template <typename T>
    typename std::enable_if<VlIsCustomStruct<T>::value, void>::type
    write_var(T& var, int width, const char* name, int dimension,
              std::uint32_t randmodeIdx = std::numeric_limits<std::uint32_t>::max()) {
        modifyMembers(var, var.memberIndices(), name, randmodeIdx);
    }

    // Register queue of non-struct types
    template <typename T, size_t N_MaxSize>
    typename std::enable_if<!VlContainsCustomStruct<T>::value, void>::type
    write_var(VlQueue<T, N_MaxSize>& var, int width, const char* name, int dimension,
              std::uint32_t randmodeIdx = std::numeric_limits<std::uint32_t>::max()) {
        if (m_vars.find(name) == m_vars.end()) {
            m_vars[name] = std::make_shared<const VlRandomArrayVarTemplate<VlQueue<T, N_MaxSize>>>(
                name, width, &var, dimension, randmodeIdx);
        }
        if (dimension > 0) {
            m_index = 0;
            clear_arr_table(name);
            record_arr_table(var, name, dimension, {}, {});
            m_vars[name]->clearCountCache();
        }
    }

    // Register queue of structs
    template <typename T, size_t N_MaxSize>
    typename std::enable_if<VlContainsCustomStruct<T>::value, void>::type
    write_var(VlQueue<T, N_MaxSize>& var, int width, const char* name, int dimension,
              std::uint32_t randmodeIdx = std::numeric_limits<std::uint32_t>::max()) {
        record_struct_arr(var, name, dimension, {}, {}, randmodeIdx);
    }
    // Register unpacked array of non-struct types
    template <typename T, std::size_t N_Depth>
    typename std::enable_if<!VlContainsCustomStruct<T>::value, void>::type
    write_var(VlUnpacked<T, N_Depth>& var, uint32_t width, const std::string& name,
              uint32_t dimension,
              std::uint32_t randmodeIdx = std::numeric_limits<std::uint32_t>::max()) {
        if (m_vars.find(name) == m_vars.end()) {
            m_vars[name]
                = std::make_shared<const VlRandomArrayVarTemplate<VlUnpacked<T, N_Depth>>>(
                    name, width, &var, dimension, randmodeIdx);
        }

        if (dimension > 0) {
            m_index = 0;
            clear_arr_table(name);
            record_arr_table(var, name, dimension, {}, {});
            m_vars[name]->clearCountCache();
        }
    }
    // Register unpacked array of structs
    template <typename T, std::size_t N_Depth>
    typename std::enable_if<VlContainsCustomStruct<T>::value, void>::type
    write_var(VlUnpacked<T, N_Depth>& var, int /*width*/, const char* name, int dimension,
              std::uint32_t randmodeIdx = std::numeric_limits<std::uint32_t>::max()) {
        record_struct_arr(var, name, dimension, {}, {}, randmodeIdx);
    }

    // Register associative array of non-struct types
    template <typename T_Key, typename T_Value, typename T_Compare>
    typename std::enable_if<!VlContainsCustomStruct<T_Value>::value, void>::type
    write_var(VlAssocArray<T_Key, T_Value, T_Compare>& var, int width, const char* name,
              int dimension,
              std::uint32_t randmodeIdx = std::numeric_limits<std::uint32_t>::max()) {
        using Array = VlAssocArray<T_Key, T_Value, T_Compare>;
        if (m_vars.find(name) == m_vars.end()) {
            std::vector<size_t> keyWidths;
            VlRandomAssocKeyWidths<Array>::push(keyWidths);
            m_vars[name] = std::make_shared<const VlRandomArrayVarTemplate<Array>>(
                name, width, &var, dimension, randmodeIdx, keyWidths);
        }
        if (dimension > 0) {
            m_index = 0;
            clear_arr_table(name);
            record_arr_table(var, name, dimension, {}, {});
            m_vars[name]->clearCountCache();
        }
    }

    // Register associative array of structs
    template <typename T_Key, typename T_Value, typename T_Compare>
    typename std::enable_if<VlContainsCustomStruct<T_Value>::value, void>::type
    write_var(VlAssocArray<T_Key, T_Value, T_Compare>& var, int /*width*/, const char* name,
              int dimension,
              std::uint32_t randmodeIdx = std::numeric_limits<std::uint32_t>::max()) {
        record_struct_arr(var, name, dimension, {}, {}, randmodeIdx);
    }

    // ---  Record Arrays: flat and struct  ---

    // Record a flat (non-class) element into the array variable table
    template <typename T>
    typename std::enable_if<!std::is_class<T>::value || VlIsVlWide<T>::value, void>::type
    record_arr_table(T& var, const std::string& name, int /*dimension*/,
                     std::vector<IData> indices, std::vector<size_t> idxWidths) {
        const std::string key = generateKey(name, m_index);
        m_arr_vars[key] = std::make_shared<ArrayInfo>(name, &var, m_index, indices, idxWidths);
        ++m_index;
    }

    template <typename T>
    typename std::enable_if<!std::is_class<T>::value || VlIsVlWide<T>::value, void>::type
    update_arr_table(T& var, const std::string& name, int /*dimension*/) {
        const std::string key = generateKey(name, m_index++);
        const auto it = m_arr_vars.find(key);
        assert(it != m_arr_vars.end());
        const ArrayInfo& arrayInfo = *it->second;
        it->second = std::make_shared<const ArrayInfo>(arrayInfo.m_name, &var, arrayInfo.m_index,
                                                       arrayInfo.m_indices, arrayInfo.m_idxWidths);
    }

    // This is the "Sender" API for the generated code.
    // The elements to make distinct are taken from the array element table at
    // solve time, so a container resized by the solver is handled correctly.
    struct UniqueOperand final {
        const char* namep;
        const char* sizep;
    };

private:
    auto findUniqueVar(const std::string& name) const { return m_vars.find(name); }
    auto findUniqueVar(const UniqueOperand& operand) const {
        if (operand.sizep && sizingAny({operand.sizep})) return m_vars.end();
        return m_vars.find(operand.namep);
    }
    template <typename T_Operand>
    std::string guardedUniqueExpr(std::initializer_list<T_Operand> operands, bool recordOrder);

public:
    std::string uniqueExpr(std::initializer_list<const char*> names, bool recordOrder);
    std::string uniqueExpr(bool recordOrder, std::initializer_list<UniqueOperand> operands);
    void rand_unique(const std::string& name, const uint32_t key, const std::string& size = {}) {
        if (m_sizePhase && m_sizePhaseVars.count(size)) return;
        m_uniqueArrays[key].insert(name);
    }

    // Recursively record all elements in an unpacked array
    template <typename T, std::size_t N_Depth>
    void record_arr_table(VlUnpacked<T, N_Depth>& var, const std::string& name, int dimension,
                          std::vector<IData> indices, std::vector<size_t> idxWidths) {
        if ((dimension > 0) && (N_Depth != 0)) {
            idxWidths.push_back(32);
            for (size_t i = 0; i < N_Depth; ++i) {
                const std::string indexed_name = name + "[" + std::to_string(i) + "]";
                indices.push_back(i);
                record_arr_table(var.operator[](i), indexed_name, dimension - 1, indices,
                                 idxWidths);
                indices.pop_back();
            }
        }
    }

    // Recursively update pointers to all elements in an unpacked array
    template <typename T, std::size_t N_Depth>
    void update_arr_table(VlUnpacked<T, N_Depth>& var, const std::string& name, int dimension) {
        assert(dimension > 0);
        for (size_t i = 0; i < N_Depth; ++i) {
            update_arr_table(var[i], name + "[" + std::to_string(i) + "]", dimension - 1);
        }
    }

    // Recursively record all elements in a queue
    template <typename T, size_t N_MaxSize>
    void record_arr_table(VlQueue<T, N_MaxSize>& var, const std::string& name, int dimension,
                          std::vector<IData> indices, std::vector<size_t> idxWidths) {
        if ((dimension > 0) && (var.size() != 0)) {
            idxWidths.push_back(32);
            for (size_t i = 0; i < var.size(); ++i) {
                const std::string indexed_name = name + "[" + std::to_string(i) + "]";
                indices.push_back(i);
                record_arr_table(var.atWrite(i), indexed_name, dimension - 1, indices, idxWidths);
                indices.pop_back();
            }
        }
    }

    // Recursively update pointers to all elements in a queue
    template <typename T, size_t N_MaxSize>
    void update_arr_table(VlQueue<T, N_MaxSize>& var, const std::string& name, int dimension) {
        assert(dimension > 0);
        for (size_t i = 0; i < var.size(); ++i) {
            update_arr_table(var.atWrite(i), name + "[" + std::to_string(i) + "]", dimension - 1);
        }
    }

    // Recursively record all elements in an associative array
    template <typename T_Key, typename T_Value, typename T_Compare>
    void record_arr_table(VlAssocArray<T_Key, T_Value, T_Compare>& var, const std::string& name,
                          int dimension, std::vector<IData> indices,
                          std::vector<size_t> idxWidths) {
        if ((dimension > 0) && (var.size() != 0)) {
            for (auto it = var.begin(); it != var.end(); ++it) {
                const T_Key& key = it->first;
                const T_Value& value = it->second;

                std::string indexed_name;
                std::vector<size_t> integral_index;
                size_t idx_width = 0;

                process_key(key, indexed_name, integral_index, name, idx_width);

                // Update indices and widths
                idxWidths.push_back(idx_width);
                indices.insert(indices.end(), integral_index.begin(), integral_index.end());

                record_arr_table(var.atWrite(key), indexed_name, dimension - 1, indices,
                                 idxWidths);

                // Cleanup indices and widths
                idxWidths.pop_back();
                indices.resize(indices.size() - integral_index.size());
            }
        }
    }

    // Recursively update pointers to all elements in an associative array
    template <typename T_Key, typename T_Value, typename T_Compare>
    void update_arr_table(VlAssocArray<T_Key, T_Value, T_Compare>& var, const std::string& name,
                          int dimension) {
        assert(dimension > 0);
        for (auto it = var.begin(); it != var.end(); ++it) {
            const T_Key& key = it->first;
            std::string indexed_name;
            std::vector<size_t> integral_index;
            size_t idx_width = 0;
            process_key(key, indexed_name, integral_index, name, idx_width);
            update_arr_table(var.atWrite(key), indexed_name, dimension - 1);
        }
    }

    // Register a single structArray element via write_var
    template <typename T>
    typename std::enable_if<VlContainsCustomStruct<T>::value, void>::type
    record_struct_arr(T& var, const std::string& name, int /*dimension*/,
                      std::vector<IData> indices, std::vector<size_t> idxWidths,
                      std::uint32_t randmodeIdx) {
        std::ostringstream oss;
        for (size_t i = 0; i < indices.size(); ++i) {
            oss << std::hex << std::setw(int((idxWidths[i] + 3) / 4)) << std::setfill('0')
                << static_cast<int>(indices[i]);
            if (i < indices.size() - 1) oss << ".";
        }
        write_var(var, 1ULL,
                  oss.str().length() > 0 ? (name + "." + oss.str()).c_str() : name.c_str(), 1ULL,
                  randmodeIdx);
    }

    template <typename T>
    typename std::enable_if<VlContainsCustomStruct<T>::value, void>::type
    update_struct_arr(T& var, const std::string& name) {
        update_var(var, name.c_str());
    }

    // Recursively process VlUnpacked of structs
    template <typename T, std::size_t N_Depth>
    void record_struct_arr(VlUnpacked<T, N_Depth>& var, const std::string& name, int dimension,
                           std::vector<IData> indices, std::vector<size_t> idxWidths,
                           std::uint32_t randmodeIdx) {
        if (dimension > 0 && N_Depth != 0) {
            constexpr size_t idx_width = VL_CLOG2_CE_Q(N_Depth);
            idxWidths.push_back(idx_width);
            for (size_t i = 0; i < N_Depth; ++i) {
                indices.push_back(i);
                record_struct_arr(var.operator[](i), name, dimension - 1, indices, idxWidths,
                                  randmodeIdx);
                indices.pop_back();
            }
        }
    }

    template <typename T, std::size_t N_Depth>
    void update_struct_arr(VlUnpacked<T, N_Depth>& var, const std::string& name) {
        constexpr size_t idx_width = VL_CLOG2_CE_Q(N_Depth);
        for (size_t i = 0; i < N_Depth; ++i) {
            std::ostringstream oss;
            oss << name << "." << std::hex << std::setw(int((idx_width + 3) / 4))
                << std::setfill('0') << static_cast<int>(i);
            update_struct_arr(var[i], oss.str());
        }
    }

    // Recursively process VlQueue of structs
    template <typename T, size_t N_MaxSize>
    void record_struct_arr(VlQueue<T, N_MaxSize>& var, const std::string& name, int dimension,
                           std::vector<IData> indices, std::vector<size_t> idxWidths,
                           std::uint32_t randmodeIdx) {
        if ((dimension > 0) && (var.size() != 0)) {
            idxWidths.push_back(32);
            for (size_t i = 0; i < var.size(); ++i) {
                indices.push_back(i);
                record_struct_arr(var.atWrite(i), name, dimension - 1, indices, idxWidths,
                                  randmodeIdx);
                indices.pop_back();
            }
        }
    }

    template <typename T, size_t N_MaxSize>
    void update_struct_arr(VlQueue<T, N_MaxSize>& var, const std::string& name) {
        for (size_t i = 0; i < var.size(); ++i) {
            std::ostringstream oss;
            oss << name << "." << std::hex << std::setw(8) << std::setfill('0')
                << static_cast<int>(i);
            update_struct_arr(var.atWrite(i), oss.str());
        }
    }

    // Recursively process associative arrays of structs
    template <typename T_Key, typename T_Value, typename T_Compare>
    void record_struct_arr(VlAssocArray<T_Key, T_Value, T_Compare>& var, const std::string& name,
                           int dimension, const std::vector<IData>& indices,
                           const std::vector<size_t>& idxWidths, std::uint32_t randmodeIdx) {
        if ((dimension > 0) && (!var.empty())) {
            for (auto it = var.begin(); it != var.end(); ++it) {
                const T_Key& key = it->first;
                const std::string result = assocStructKeyName(key);
                record_struct_arr(var.atWrite(key), name + "." + result, dimension - 1, indices,
                                  idxWidths, randmodeIdx);
            }
        }
    }

    template <typename T_Key, typename T_Value, typename T_Compare>
    void update_struct_arr(VlAssocArray<T_Key, T_Value, T_Compare>& var, const std::string& name) {
        for (auto it = var.begin(); it != var.end(); ++it) {
            const T_Key& key = it->first;

            const std::string result = assocStructKeyName(key);
            update_struct_arr(var.atWrite(key), name + "." + result);
        }
    }

    // ---  Helper functions  ---

    // Helper: Register all members of a user-defined struct
    template <typename T, std::size_t... I>
    void modifyMembers(T& obj, std::index_sequence<I...>, const std::string& baseName,
                       std::uint32_t randmodeIdx) {
        obj.registerMemberDomains(*this, baseName);
        // Use the indices to access each member via std::get
        (void)std::initializer_list<int>{
            (write_var(std::get<I>(obj.getMembers(obj)), obj.memberWidth()[I],
                       (baseName + "." + obj.memberNames()[I]).c_str(), obj.memberDimension()[I],
                       randmodeIdx),
             0)...};
    }

    template <typename T, std::size_t... I>
    void updateMembers(T& obj, std::index_sequence<I...>, const std::string& baseName) {
        (void)std::initializer_list<int>{
            (update_var(std::get<I>(obj.getMembers(obj)),
                        (baseName + "." + obj.memberNames()[I]).c_str()),
             0)...};
    }

    template <typename T>
    typename std::enable_if<!VlContainsCustomStruct<T>::value && !IsVlUnpacked<T>::value,
                            void>::type
    update_var(T& var, const char* name) {
        auto it = m_vars.find(name);
        assert(it != m_vars.end());
        it->second = std::make_shared<const VlRandomVar>(
            name, it->second->width(), &var, it->second->dimension(), it->second->randModeIdx());
    }

    template <typename T>
    typename std::enable_if<VlIsCustomStruct<T>::value, void>::type update_var(T& var,
                                                                               const char* name) {
        updateMembers(var, var.memberIndices(), name);
    }

    template <typename T, size_t N_MaxSize>
    typename std::enable_if<!VlContainsCustomStruct<T>::value, void>::type
    update_var(VlQueue<T, N_MaxSize>& var, const char* name) {
        auto it = m_vars.find(name);
        assert(it != m_vars.end());
        const int dimension = it->second->dimension();
        it->second = std::make_shared<const VlRandomArrayVarTemplate<VlQueue<T, N_MaxSize>>>(
            name, it->second->width(), &var, dimension, it->second->randModeIdx());
        m_index = 0;
        update_arr_table(var, name, dimension);
    }

    template <typename T, size_t N_MaxSize>
    typename std::enable_if<VlContainsCustomStruct<T>::value, void>::type
    update_var(VlQueue<T, N_MaxSize>& var, const char* name) {
        update_struct_arr(var, name);
    }

    template <typename T, std::size_t N_Depth>
    typename std::enable_if<!VlContainsCustomStruct<T>::value, void>::type
    update_var(VlUnpacked<T, N_Depth>& var, const char* name) {
        auto it = m_vars.find(name);
        assert(it != m_vars.end());
        const int dimension = it->second->dimension();
        it->second = std::make_shared<const VlRandomArrayVarTemplate<VlUnpacked<T, N_Depth>>>(
            name, it->second->width(), &var, dimension, it->second->randModeIdx());
        m_index = 0;
        update_arr_table(var, name, dimension);
    }

    template <typename T, std::size_t N_Depth>
    typename std::enable_if<VlContainsCustomStruct<T>::value, void>::type
    update_var(VlUnpacked<T, N_Depth>& var, const char* name) {
        update_struct_arr(var, name);
    }

    template <typename T_Key, typename T_Value, typename T_Compare>
    typename std::enable_if<!VlContainsCustomStruct<T_Value>::value, void>::type
    update_var(VlAssocArray<T_Key, T_Value, T_Compare>& var, const char* name) {
        using Array = VlAssocArray<T_Key, T_Value, T_Compare>;
        auto it = m_vars.find(name);
        assert(it != m_vars.end());
        const int dimension = it->second->dimension();
        std::vector<size_t> keyWidths;
        VlRandomAssocKeyWidths<Array>::push(keyWidths);
        it->second = std::make_shared<const VlRandomArrayVarTemplate<Array>>(
            name, it->second->width(), &var, dimension, it->second->randModeIdx(), keyWidths);
        m_index = 0;
        update_arr_table(var, name, dimension);
    }

    template <typename T_Key, typename T_Value, typename T_Compare>
    typename std::enable_if<VlContainsCustomStruct<T_Value>::value, void>::type
    update_var(VlAssocArray<T_Key, T_Value, T_Compare>& var, const char* name) {
        update_struct_arr(var, name);
    }

    // Helper: Generate unique variable key from name and index
    static std::string generateKey(const std::string& name, int idx) {
        if (!name.empty() && name[0] == '\\') {
            const size_t space_pos = name.find(' ');
            return (space_pos != std::string::npos ? name.substr(0, space_pos) : name)
                   + std::to_string(idx);
        }
        const size_t bracket_pos = name.find('[');
        return (bracket_pos != std::string::npos ? name.substr(0, bracket_pos) : name)
               + std::to_string(idx);
    }

    // Helper: Clear existing array element entries for a base name
    void clear_arr_table(const std::string& name) {
        for (int index = 0;; ++index) {
            const std::string key = generateKey(name, index);
            const auto it = m_arr_vars.find(key);
            if (it == m_arr_vars.end()) break;
            m_arr_vars.erase(it);
        }
    }

    // varNames are the solver variables the constraint names, kept without copying until
    // clearConstraints(), so they must live that long (the generated code passes literals)
    std::string functionTerm(const std::string& result, unsigned width);
    std::string functionTerm(const std::string& result, unsigned width,
                             std::initializer_list<std::string> inputs);
    std::string orderReference(std::string name, unsigned depth) {
        m_orderNames.emplace_back(depth, name);
        return name;
    }
    std::string orderBranch(std::string term, OrderNames names) {
        for (const auto& read : names) m_orderNames.emplace_back(read.first, read.second);
        return term;
    }
    void hard(std::string constraint) {
        m_legacyHard.insert(m_constraints.size());
        hard(std::move(constraint), {});
    }
    void hard(std::string constraint, std::initializer_list<const char*> varNames,
              const char* filename, uint32_t linenum, const char* source, OrderNames order) {
        hardOrder(takeOrder(order));
        hard(std::move(constraint), varNames, filename, linenum, source);
    }
    void hard(std::string constraint, std::initializer_list<const char*> varNames,
              const char* filename = "", uint32_t linenum = 0, const char* source = "");
    // Called while constructing a generated soft term. Keep the resolved name even when
    // rand_mode supplies a constant for this field; then finish the range in soft().
    std::string rowOperand(const std::string& root, std::initializer_list<std::string> coordinates,
                           bool extentOnly = false);
    std::string softReference(std::string name) {
        m_softVariables.append(name).push_back('\0');
        return name;
    }
    void soft(std::string constraint, std::initializer_list<const char*> variables,
              const char* filename, uint32_t linenum, const char* source);
    void soft(std::string constraint, std::initializer_list<const char*> variables,
              const char* filename, uint32_t linenum, const char* source, OrderNames order) {
        soft(std::move(constraint), variables, filename, linenum, source);
        m_softConstraints.back().order = takeOrder(order);
    }
    void soft(std::string constraint, const char* = "", uint32_t = 0, const char* = "") {
        m_softConstraints.push_back({std::move(constraint), std::string::npos, 0, {}});
    }
    void dist(std::string choice, bool sourceSoft, std::initializer_list<const char*> variables,
              const char* filename, uint32_t linenum, const char* source) {
        soft(std::move(choice), variables, filename, linenum, source);
        m_softConstraints.back().kind = sourceSoft ? SoftKind::SOFT_DIST : SoftKind::DIST;
    }
    void dist(std::string choice, bool sourceSoft, std::initializer_list<const char*> variables,
              const char* filename, uint32_t linenum, const char* source, OrderNames order) {
        dist(std::move(choice), sourceSoft, variables, filename, linenum, source);
        m_softConstraints.back().order = takeOrder(order);
    }
    template <size_t N>
    void dist(std::string choice, bool sourceSoft, std::initializer_list<const char*> variables,
              const char* filename, uint32_t linenum, const char* source,
              std::array<DistItem, N>&& items, DistValue ticket, std::string target = {}) {
        dist(std::move(choice), sourceSoft, variables, filename, linenum, source);
        m_softConstraints.back().distIndex = m_distChoices.size();
        const bool symbolic = std::any_of(items.begin(), items.end(), [](const DistItem& item) {
            return item.count.solverBits != 0;
        });
        m_distItems.insert(m_distItems.end(), std::make_move_iterator(items.begin()),
                           std::make_move_iterator(items.end()));
        m_distChoices.push_back(
            {m_distItems.size(), std::move(ticket), symbolic, std::move(target)});
    }
    template <size_t N>
    void dist(std::string choice, bool sourceSoft, std::initializer_list<const char*> variables,
              const char* filename, uint32_t linenum, const char* source, OrderNames order,
              std::array<DistItem, N>&& items, DistValue ticket, std::string target = {}) {
        dist(std::move(choice), sourceSoft, variables, filename, linenum, source, std::move(items),
             std::move(ticket), std::move(target));
        m_softConstraints.back().order = takeOrder(order);
    }
    // name is kept without copying until clearConstraints(), like hard()'s varNames, so it
    // must live that long (the generated code passes literals)
    void pin_var(const char* name, int width, uint64_t value) {
        std::string constraint = "(__Vbv (= "s + name + " (_ bv" + std::to_string(value) + " "
                                 + std::to_string(width) + ")))";
        hard(std::move(constraint), {name});
    }
    void disable_soft(const std::string& name, const std::string& sizeName = "") {
        m_softDisables.push_back({name, sizeName, m_softConstraints.size(), nullptr, 0, 0});
    }
    template <typename T>
    void disable_soft(const std::string& name, const std::string& sizeName, T& field, int width,
                      int dimension) {
        m_softDisables.push_back(
            {name, sizeName, m_softConstraints.size(), &field, width, dimension});
    }
    // Constrain a variable to the values of its type in every solve
    void var_domain(const std::string& name, const std::string& predicate) {
        m_varDomains[name] = predicate;
    }
    void clearConstraints();
    void clearAll();  // Clear both constraints and variables
    // Copy the randc cycle of another generator of the same object
    void randcStateFrom(const VlRandomizer& other) {
        m_randcUsedValues = other.m_randcUsedValues;
        m_randcConstraintHash = other.m_randcConstraintHash;
    }
    std::string membershipTerm(std::string predicate) {
        const std::string suffix = std::to_string(m_membershipPredicates.size());
        m_membershipPredicates.emplace_back(std::move(predicate));
        return "(__Vbv (__Vmembership" + suffix + " __Vwitness" + suffix + "))";
    }
    std::string foreachSizeTerm(const std::string& predicate, size_t rank = 0, bool any = false) {
        if (!m_sizePhase) return "#b1";
        m_quantifiedSize = true;
        std::string vars;
        if (!rank) vars = "(__VforeachIdx (_ BitVec 32))";
        for (size_t i = 0; i < rank; ++i)
            vars += "(__VforeachIdx" + std::to_string(i) + " (_ BitVec 32))";
        return std::string{any ? "(__Vbv (exists (" : "(__Vbv (forall ("} + vars + ") (__Vbool "
               + predicate + ")))";
    }
    bool sizePhase() const { return m_sizePhase; }
    std::string shapeAt(const std::string& array, std::string extent,
                        std::initializer_list<std::pair<std::string, IData>> indices) {
        return shapeExtent(array, std::move(extent), indices);
    }

private:
    template <typename Coordinates>
    std::string shapeExtent(const std::string& array, std::string extent,
                            const Coordinates& indices) {
        std::string address;
        size_t depth = 0;
        for (const auto& coordinate : indices) {
            const std::string& index = coordinate.first;
            const auto key = std::make_pair(array, ++depth);
            const auto symbol = m_shapeSymbols.emplace(key, m_shapeSymbols.size()).first->second;
            address = address.empty() ? index : "(concat " + address + " " + index + ")";
            std::string row = "(select __Vshape" + std::to_string(symbol) + " " + address + ")";
            if (coordinate.second) {
                row = "(ite (bvule " + row + " (_ bv" + std::to_string(coordinate.second)
                      + " 32)) " + row + " #x00000000)";
            } else {
                row = "(bvand " + row + " #x7fffffff)";
            }
            // Indexing a missing subarray yields an empty array, whose size is zero.
            extent = "(ite (bvult " + index + " " + extent + ") " + row + " #x00000000)";
        }
        return extent;
    }

public:
    void sizePhase(bool flag, std::initializer_list<const char*> sizes = {}) {
        if (flag) m_priorRowSizes.reset();
        m_sizePhase = flag;
        m_sizePhaseVars.clear();
        m_sizePhaseVars.insert(sizes.begin(), sizes.end());
        m_rowDepth = 0;
    }
    std::string classSizeUse(const std::string& name, std::string guard, bool soft,
                             int boundRank = -1) {
        if (m_sizePhase && !m_rowDepth && m_sizePhaseVars.count(name)) {
            // Moving a guard outside a symbolic foreach must bind its indices again.
            // One matching element suffices to activate a reference to the outer size.
            if (boundRank >= 0) guard = foreachSizeTerm(guard, boundRank, true);
            return scopeSizeUse(name, std::move(guard), soft);
        }
        return name;
    }
    void priorScopeSize(const std::string& name, IData prior) {
        auto& scope = m_scopeSizes[name];
        scope.activation.term = name;
        scope.prior = prior;
    }
    std::string scopeSizeUse(const std::string& name, std::string guard, bool soft) {
        m_scopeSizes[name].activation.uses.emplace_back(
            soft ? m_softVariableBegin : std::string::npos, std::move(guard));
        return name;
    }
    bool beforeRowDepth(size_t depth) const { return m_sizePhase && m_rowDepth < depth; }
    void beginRowSizes() {
        if (!m_rowDepth) m_priorRowSizes = std::make_shared<std::map<const void*, IData>>();
        ++m_rowDepth;
    }
    bool solveRowSizes(VlRNGReseeds& rngr) {
        if (!next(rngr)) return false;
        for (const auto& entry : m_rowSizes) entry.second->resize(entry.second->size);
        return true;
    }
    template <typename T, typename... Indices>
    std::string rowSizeAt(const std::string& array, size_t depth, bool enabled, T& rows,
                          Indices... indices) {
        std::string term = rowSizeAtImpl(nullptr, false, depth, enabled, rows, indices...);
        return bindRowSize(array, depth, std::move(term), {static_cast<IData>(indices)...});
    }
    template <typename T, typename... Indices>
    std::string softRowSizeAt(const char* rootSize, std::initializer_list<IData> capacities,
                              const std::string& guard, const std::string& operand,
                              const std::string& array, size_t depth, bool enabled, T& rows,
                              Indices... indices) {
        if (!enabled || !beforeRowDepth(depth)) {
            return optionalRowSizeAt(guard, operand, array, depth, enabled, rows, indices...);
        }
        // Emit the preference in its original position, with the original operand for
        // disable soft. The same row is bound to concrete storage after allocation.
        softReference(concreteExtentOperand(operand, array, indices...));
        std::array<std::pair<std::string, IData>, sizeof...(Indices)> coordinates;
        size_t dimension = 0;
        for (const IData index : {static_cast<IData>(indices)...}) {
            coordinates[dimension]
                = {"(_ bv" + std::to_string(index) + " 32)", capacities.begin()[dimension]};
            ++dimension;
        }
        const std::string outer
            = *rootSize ? std::string{rootSize} : "(_ bv" + std::to_string(rows.size()) + " 32)";
        return shapeExtent(array, outer, coordinates);
    }
    template <typename T, typename... Indices>
    std::string selectedRowSizeAt(const char* rootSize, std::initializer_list<IData> capacities,
                                  const std::string& guard, bool soft, const std::string& array,
                                  size_t depth, bool enabled, T& rows, const Indices&... indices) {
        if (soft) softReference(rowOperand(array, {indices...}, true));
        std::array<std::pair<std::string, IData>, sizeof...(Indices)> coordinates;
        size_t dimension = 0;
        for (const std::string& index : {indices...}) {
            coordinates[dimension] = {index, capacities.begin()[dimension]};
            ++dimension;
        }
        const std::string outer = enabled && *rootSize && beforeRowDepth(1)
                                      ? std::string{rootSize}
                                      : "(_ bv" + std::to_string(rows.size()) + " 32)";
        bindSelectedRows(array, depth, enabled, soft, guard, "", rows, indices...);
        return shapeExtent(array, outer, coordinates);
    }
    template <typename T, typename... Indices>
    std::string optionalRowSizeAt(const std::string& guard, const std::string& softOperand,
                                  const std::string& array, size_t depth, bool enabled, T& rows,
                                  Indices... indices) {
        if (!softOperand.empty()) {
            softReference(concreteExtentOperand(softOperand, array, indices...));
        }
        std::string term
            = rowSizeAtImpl(&guard, !softOperand.empty(), depth, enabled, rows, indices...);
        return bindRowSize(array, depth, std::move(term), {static_cast<IData>(indices)...});
    }

private:
    template <typename... Indices>
    std::string concreteExtentOperand(const std::string& name, const std::string& root,
                                      Indices... indices) {
        if (root.empty() || sizeof...(indices) == 0) return name;
        const std::string extent = name + ".size()";
        m_rowOperands.emplace(
            extent,
            RowOperand{root,
                       {("(_ bv" + std::to_string(static_cast<IData>(indices)) + " 32)")...},
                       true});
        return extent;
    }
    template <typename Row>
    void bindSelectedRows(const std::string& array, size_t depth, bool enabled, bool soft,
                          const std::string& guard, const std::string& address, Row& row) {
        m_shapeBindings[{array, depth}][address]
            = rowSizeAtImpl(&guard, soft, depth, enabled, row);
    }
    template <typename Rows, typename... Indices>
    void bindSelectedRows(const std::string& array, size_t depth, bool enabled, bool soft,
                          const std::string& guard, const std::string& prefix, Rows& rows,
                          const std::string& index, const Indices&... rest) {
        const size_t dimension = depth - sizeof...(rest);
        if (enabled && beforeRowDepth(dimension)) return;
        for (int32_t i = 0; i < rows.size(); ++i) {
            const std::string word = "(_ bv" + std::to_string(i) + " 32)";
            const std::string address
                = prefix.empty() ? word : "(concat " + prefix + " " + word + ")";
            const std::string selected
                = "(bvand " + guard + " (__Vbv (= " + index + " " + word + ")))";
            auto& row = rows.atWrite(i);
            if (sizeof...(rest))
                m_shapeBindings[{array, dimension}].emplace(
                    address, "(_ bv" + std::to_string(row.size()) + " 32)");
            bindSelectedRows(array, depth, enabled, soft, selected, address, row, rest...);
        }
    }
    std::string bindRowSize(const std::string& array, size_t depth, std::string term,
                            std::initializer_list<IData> indices) {
        if (m_sizePhase && depth <= m_rowDepth && !array.empty() && indices.size()) {
            std::string address;
            for (const IData index : indices) {
                const std::string word = "(_ bv" + std::to_string(index) + " 32)";
                address = address.empty() ? word : "(concat " + address + " " + word + ")";
            }
            m_shapeBindings[{array, depth}][address] = term;
        }
        return term;
    }
    template <typename T, size_t N>
    std::string rowSizeAtImpl(const std::string* guardp, bool soft, size_t depth, bool enabled,
                              VlQueue<T, N>& row) {
        const auto size = static_cast<IData>(row.size());
        const auto constant = [size]() { return "(_ bv" + std::to_string(size) + " 32)"; };
        if (!enabled || !m_priorRowSizes) return constant();
        if (depth != m_rowDepth) {
            const auto prior = m_priorRowSizes->find(&row);
            if (prior == m_priorRowSizes->end() || prior->second == size) return constant();
            // The final value solve must still select a branch supporting the changed size.
        } else if (guardp) {
            m_priorRowSizes->emplace(&row, size);
        }
        // Bind aliases to the same size, and distinct rows to distinct solver variables.
        std::string term;
        if (depth == m_rowDepth) {
            const auto inserted
                = m_rowNames.emplace(&row, "__Vobject_size_" + std::to_string(m_rowNames.size()));
            const std::string& key = inserted.first->second;
            auto& state = m_rowSizes[key];
            if (!state) {
                state = std::make_shared<RowSize>(
                    RowSize{size, [&row](IData length) { row.resize(length); }});
                write_var(state->size, 32, key, 0);
                hardDomain("(__Vbv (bvsge " + key + " #x00000000))", {key.c_str()});
                if (N)
                    hardDomain("(__Vbv (bvule " + key + " (_ bv" + std::to_string(N) + " 32)))",
                               {key.c_str()});
            }
            state->required |= !guardp;
            if (state->required) return key;
            term = key;
        } else {
            term = constant();
        }
        auto& activation = m_rowActivation[&row];
        activation.term = term;
        if (guardp) {
            activation.uses.emplace_back(soft ? m_softVariableBegin : std::string::npos, *guardp);
        } else {
            activation.required = true;
        }
        return term;
    }
    template <typename T, size_t N, typename... Indices>
    std::string rowSizeAtImpl(const std::string* guardp, bool soft, size_t depth, bool enabled,
                              VlQueue<T, N>& rows, int32_t index, Indices... rest) {
        if (index < 0 || index >= rows.size()) return "#x00000000";
        return rowSizeAtImpl(guardp, soft, depth, enabled, rows.atWrite(index), rest...);
    }
    template <typename T, size_t N, typename... Indices>
    std::string rowSizeAtImpl(const std::string* guardp, bool soft, size_t depth, bool enabled,
                              VlUnpacked<T, N>& rows, int32_t index, Indices... rest) {
        if (static_cast<size_t>(index) >= N) return "#x00000000";
        return rowSizeAtImpl(guardp, soft, depth, enabled, rows[index], rest...);
    }

public:
    bool sizingAny(std::initializer_list<const char*> sizes) const {
        return m_sizePhase && std::any_of(sizes.begin(), sizes.end(), [this](const char* sizep) {
                   return m_sizePhaseVars.count(sizep);
               });
    }
    void markRandc(const std::string& name, std::set<std::string>& history);
    void markRandc(const std::string& name);  // Mark variable as randc for cyclic tracking
    void solveBefore(const std::string& beforeName,
                     const std::string& afterName);  // Register solve-before ordering
    void set_randmode(const VlQueue<CData>& randmode) { m_randmodep = &randmode; }
    // Shared across all instances; consulted instead of m_randmodep for vars marked via
    // mark_var_static().
    void set_static_randmode(const VlQueue<CData>& randmode) { m_static_randmodep = &randmode; }
    void mark_var_static(const char* const name) { m_staticVars.insert(name); }
#ifdef VL_DEBUG
    void dump() const;
#endif
};
// Emit only the values in the native array. Packed values use SMT array selects;
// fields of unpacked structs have individually registered solver names.
struct VlRandAssocOrder final {
    VlRandomizer* genp = nullptr;
    unsigned depth = 0;
};
template <typename Getter>
struct VlRandAssocLookup final {
    const std::string& field;
    const Getter& get;
    int width;
    const char* filename;
    int lineno;

    VlRandAssocOrder order;

    template <typename Key>
    std::string childName(const std::string& name, const Key& key) const {
        if (name.empty()) return "";
        if (!field.empty()) return name + "." + VlRandomizer::assocStructKeyName(key);
        std::ostringstream os;
        os << "(select " << name << ' ';
        VlRandomVar::emitBits(os, sizeof(Key) * 8, &key);
        os << ')';
        return os.str();
    }
    template <typename V>
    void emit(std::ostream& os, const V& value, const std::string& name, bool) const {
        if (name.empty()) {
            VlRandomVar::emitBits(os, width, &get(value));
        } else if (order.genp) {
            os << order.genp->orderReference(name + field, order.depth);
        } else {
            os << name << field;
        }
    }
    template <typename Array, typename StateKey, typename... Rest>
    void emit(std::ostream& os, const Array& array, const std::string& name, bool concretePath,
              const VlRandAssocKnownIndex<StateKey>& index, const Rest&... rest) const {
        const typename Array::key_type key = index.value;
        if (array.exists(key)) {
            emit(os, array.at(key), childName(name, key), concretePath, rest...);
        } else {
            const auto& missing
                = concretePath ? vlRandAssocDefault(array, filename, lineno) : array.atDefault();
            emit(os, missing, "", concretePath, rest...);
        }
    }
    template <typename Array, typename... Rest>
    void emit(std::ostream& os, const Array& array, const std::string& name, bool concretePath,
              const VlRandAssocIndex& index, const Rest&... rest) const {
        // A disabled rand variable contributes its current value as an SMT literal.
        if (!index.term.empty() && index.term.front() == '#') {
            typename Array::key_type key{};
            VlRandomVar::setBits(index.width, &key, index.term);
            emit(os, array, name, concretePath, vlRandAssocKnownIndex(key), rest...);
            return;
        }
        os << "(let ((__VassocKey " << index.term << ")) ";
        for (const auto& entry : array) {
            os << "(ite (= __VassocKey ";
            VlRandomVar::emitBits(os, index.width, &entry.first);
            os << ") ";
            emit(os, entry.second, childName(name, entry.first), false, rest...);
            os << ' ';
        }
        emit(os, array.atDefault(), "", false, rest...);
        os << std::string(array.size() + 1, ')');
    }
};
template <typename Array, typename Getter, typename... Indices>
std::string vlRandAssocSelect(const Array& array, const std::string& name, int width,
                              const std::string& field, const Getter& get, const char* filename,
                              int lineno, VlRandAssocOrder order, const Indices&... indices) {
    std::ostringstream os;
    const VlRandAssocLookup<Getter> lookup{field, get, width, filename, lineno, order};
    lookup.emit(os, array, name, true, indices...);
    return os.str();
}
template <typename Array, typename Getter, typename... Indices>
std::string vlRandAssocSelect(const Array& array, const std::string& name, int width,
                              const std::string& field, const Getter& get, const char* filename,
                              int lineno, const Indices&... indices) {
    return vlRandAssocSelect(array, name, width, field, get, filename, lineno, VlRandAssocOrder{},
                             indices...);
}

//=============================================================================

// Light wrapper for RNG used by std::randomize() to support scope-level randomization.
class VlStdRandomizer final : public VlRandomizer {
    // MEMBERS
    VlRNGReseeds m_rng;  // Random number generator

public:
    // CONSTRUCTORS
    VlStdRandomizer() = default;
    ~VlStdRandomizer() = default;

private:
    // Wide type specialization (>64 bits)
    template <typename T>
    typename std::enable_if<VlIsVlWide<T>::value, bool>::type
    basicStdRandomizationImpl(T& value, size_t width) {
        VL_RANDOM_RNG_W(m_rng, width, value);
        // Mask off garbage bits in last word
        const int words = VL_WORDS_I(width);
        const int bitsInLastWord = width & VL_SIZEBITS_I;
        if (bitsInLastWord) value.at(words - 1) &= VL_MASK_I(bitsInLastWord);
        return true;
    }

    // Scalar type specialization (<=64 bits)
    template <typename T>
    typename std::enable_if<!VlIsVlWide<T>::value, bool>::type
    basicStdRandomizationImpl(T& value, size_t width) {
        if (width <= 32) {
            value = VL_MASK_I(width) & VL_RANDOM_RNG_I(m_rng);
        } else {
            value = VL_MASK_Q(width) & VL_RANDOM_RNG_Q(m_rng);
        }
        return true;
    }

public:
    // Scalar/wide randomization
    template <typename T>
    bool basicStdRandomization(T& value, size_t width) {
        return basicStdRandomizationImpl(value, width);
    }

    // Unpacked array randomization
    template <typename T_Unpacked, std::size_t N_Depth>
    bool basicStdRandomization(VlUnpacked<T_Unpacked, N_Depth>& value, size_t width) {
        for (size_t i = 0; i < N_Depth; ++i) { basicStdRandomization(value.operator[](i), width); }
        return true;
    }

    // Queue/dynamic array randomization
    template <typename T_Value, size_t N_MaxSize>
    bool basicStdRandomization(VlQueue<T_Value, N_MaxSize>& value, size_t width) {
        for (int i = 0; i < value.size(); ++i) { basicStdRandomization(value.atWrite(i), width); }
        return true;
    }

    // Associative array randomization
    template <typename T_Key, typename T_Value, typename T_Compare>
    bool basicStdRandomization(VlAssocArray<T_Key, T_Value, T_Compare>& value, size_t width) {
        T_Key key;
        for (int exists = value.first(key); exists; exists = value.next(key)) {
            basicStdRandomization(value.atWrite(key), width);
        }
        return true;
    }

    // Enum randomization, 'table' holds the enum item values
    template <typename T, std::size_t N_Items>
    bool basicStdRandomization(T& value, size_t, const VlUnpacked<T, N_Items>& table) {
        value = table[VL_RANDOM_RNG_I(m_rng) % N_Items];
        return true;
    }
    template <typename T_Unpacked, std::size_t N_Depth, typename T_Table>
    bool basicStdRandomization(VlUnpacked<T_Unpacked, N_Depth>& value, size_t width,
                               const T_Table& table) {
        for (size_t i = 0; i < N_Depth; ++i) basicStdRandomization(value[i], width, table);
        return true;
    }
    template <typename T_Value, size_t N_MaxSize, typename T_Table>
    bool basicStdRandomization(VlQueue<T_Value, N_MaxSize>& value, size_t width,
                               const T_Table& table) {
        for (int i = 0; i < value.size(); ++i) {
            basicStdRandomization(value.atWrite(i), width, table);
        }
        return true;
    }
    template <typename T_Key, typename T_Value, typename T_Compare, typename T_Table>
    bool basicStdRandomization(VlAssocArray<T_Key, T_Value, T_Compare>& value, size_t width,
                               const T_Table& table) {
        T_Key key;
        for (int exists = value.first(key); exists; exists = value.next(key)) {
            basicStdRandomization(value.atWrite(key), width, table);
        }
        return true;
    }
    bool solveRowSizes() { return VlRandomizer::solveRowSizes(m_rng); }
    bool next() { return VlRandomizer::next(m_rng); }
};

#endif  // Guard
