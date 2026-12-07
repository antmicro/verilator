// -*- mode: C++; c-file-style: "cc-mode" -*-
//*************************************************************************
//
// Code available from: https://verilator.org
//
// This program is free software; you can redistribute it and/or modify it
// under the terms of either the GNU Lesser General Public License Version 3
// or the Perl Artistic License Version 2.0.
// SPDX-FileCopyrightText: 2009-2026 Wilson Snyder
// SPDX-License-Identifier: LGPL-3.0-only OR Artistic-2.0
//
// Values at the boundary between the elaborator, generated model, and VPI callbacks.
#ifndef VERILATOR_VERILATED_VPI_SYSTF_H_
#define VERILATOR_VERILATED_VPI_SYSTF_H_

#include "vltstd/vpi_user.h"

#include <algorithm>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

struct VlVpiSystfValue final {
    int width;
    bool isSigned;
    int type;
    std::string name;
    int nativeFormat = vpiVectorVal;
    std::vector<uint32_t> words;
    double real = 0;
    std::string str;
    VlVpiSystfValue(int bits, bool sign, int kind, const char* label)
        : width{bits}
        , isSigned{sign}
        , type{kind}
        , name{label}
        , words((static_cast<size_t>(bits) + 31) / 32) {}
    VlVpiSystfValue(int bits, bool sign, int kind, const char* label, uint64_t value)
        : VlVpiSystfValue{bits, sign, kind, label} {
        if (!words.empty()) words[0] = static_cast<uint32_t>(value);
        if (words.size() > 1) words[1] = static_cast<uint32_t>(value >> 32);
    }
    std::function<void(VlVpiSystfValue&)> refresh;
    std::function<void(const VlVpiSystfValue&)> store;

    static VlVpiSystfValue floating(int bits, bool sign, int kind, const char* label, double n) {
        VlVpiSystfValue v{bits, sign, kind, label};
        v.nativeFormat = vpiRealVal;
        v.real = n;
        return v;
    }
    static VlVpiSystfValue text(int, bool sign, int kind, const char* label,
                                const std::string& str) {
        VlVpiSystfValue v{static_cast<int>(str.size() * 8), sign, kind, label};
        v.nativeFormat = vpiStringVal;
        v.str = str;
        return v;
    }
    template <class T>
    static VlVpiSystfValue variable(int bits, bool sign, int kind, const char* label, T& storage) {
        VlVpiSystfValue v{bits, sign, kind, label, static_cast<uint64_t>(storage)};
        v.refresh = [&storage](VlVpiSystfValue& val) {
            val.words[0] = static_cast<uint32_t>(storage);
            if (val.words.size() > 1) val.words[1] = static_cast<uint64_t>(storage) >> 32;
        };
        v.store
            = [&storage](const VlVpiSystfValue& val) { storage = static_cast<T>(val.scalar()); };
        return v;
    }
    static VlVpiSystfValue wide(int bits, bool sign, int kind, const char* label,
                                const uint32_t* data) {
        VlVpiSystfValue v{bits, sign, kind, label};
        std::copy_n(data, v.words.size(), v.words.begin());
        return v;
    }
    template <class T>
    static VlVpiSystfValue wideVariable(int bits, bool sign, int kind, const char* label,
                                        T& storage) {
        auto v = wide(bits, sign, kind, label, storage.data());
        v.refresh = [&storage](VlVpiSystfValue& val) {
            std::copy_n(storage.data(), val.words.size(), val.words.begin());
        };
        v.store = [&storage](const VlVpiSystfValue& val) {
            std::copy(val.words.begin(), val.words.end(), storage.data());
        };
        return v;
    }
    uint64_t scalar() const {
        return words.empty() ? 0 : words[0] | (words.size() > 1 ? uint64_t{words[1]} << 32 : 0);
    }
    template <class T>
    T wideResult() const {
        T out{};
        std::copy(words.begin(), words.end(), out.data());
        return out;
    }
};

class VlVpiSystf final {
public:
    static void load(const std::string& path);
    static const s_vpi_systf_data* find(const char* name);
    static int elaborate(const s_vpi_systf_data& data, std::vector<VlVpiSystfValue> args);
    static VlVpiSystfValue invoke(const char* name, int width, std::vector<VlVpiSystfValue> args);
};

#endif
