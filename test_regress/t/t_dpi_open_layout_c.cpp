// -*- mode: C++; c-file-style: "cc-mode" -*-
//*************************************************************************
//
// This program is free software; you can redistribute it and/or modify it
// under the terms of either the GNU Lesser General Public License Version 3
// or the Perl Artistic License Version 2.0.
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: LGPL-3.0-only OR Artistic-2.0
//
//*************************************************************************

#include "svdpi.h"

#include <cstdint>
#include <cstdio>

enum class Layout : uint8_t { SCALAR, NONCANONICAL, WORDS };

static int check(const svOpenArrayHandle a, unsigned width, Layout layout) {
    const void* const basep = svGetArrayPtr(a);
    const unsigned words = SV_PACKED_DATA_NELEMS(width);
    const bool direct = layout != Layout::NONCANONICAL;
    const unsigned stride = layout == Layout::SCALAR ? 1 : words * sizeof(svBitVecVal);
    if ((basep != nullptr) != direct || svSizeOfArray(a) != (direct ? int(8 * stride) : 0)) {
        std::fprintf(stderr, "width %u: unexpected whole-array layout or size %d\n", width,
                     svSizeOfArray(a));
        return 1;
    }
    for (int i = 0; i < 8; ++i) {
        const void* const elemp = svGetArrElemPtr1(a, i);
        const auto* const bytesp = static_cast<const uint8_t*>(basep);
        if (elemp != (direct ? bytesp + i * stride : nullptr)) return 2;
        const svBitVecVal expected[] = {0x89abcd00U + unsigned(i), 0x76543210U, 0xfedcba98U};
        if (layout == Layout::SCALAR) {
            if (*static_cast<const uint8_t*>(elemp) != (expected[0] & ((1U << width) - 1))) {
                return 3;
            }
        } else {
            svBitVecVal actual[3]{};
            svGetBitArrElem1VecVal(actual, a, i);
            for (unsigned w = 0; w < words; ++w) {
                const unsigned bits = width - 32 * w;
                const uint32_t mask = bits < 32 ? (1U << bits) - 1 : UINT32_MAX;
                if ((actual[w] & mask) != (expected[w] & mask)) return 4;
                if (direct) {
                    const auto* const wordsp = static_cast<const svBitVecVal*>(elemp);
                    if ((wordsp[w] & mask) != (expected[w] & mask)) return 5;
                }
            }
        }
    }
    return 0;
}

extern "C" int check_scalar(const svOpenArrayHandle a) { return check(a, 1, Layout::SCALAR); }
extern "C" int check_bytes(const svOpenArrayHandle a) { return check(a, 8, Layout::SCALAR); }
extern "C" int check_one(const svOpenArrayHandle a) { return check(a, 1, Layout::NONCANONICAL); }
extern "C" int check_octets(const svOpenArrayHandle a) {
    return check(a, 8, Layout::NONCANONICAL);
}
extern "C" int check_matrix(const svOpenArrayHandle a) {
    return check(a, 8, Layout::NONCANONICAL);
}
extern "C" int check_shorts(const svOpenArrayHandle a) {
    return check(a, 16, Layout::NONCANONICAL);
}
extern "C" int check_mid(const svOpenArrayHandle a) { return check(a, 17, Layout::WORDS); }
extern "C" int check_words(const svOpenArrayHandle a) { return check(a, 32, Layout::WORDS); }
extern "C" int check_quads(const svOpenArrayHandle a) {
    return check(a, 64, Layout::NONCANONICAL);
}
extern "C" int check_wide(const svOpenArrayHandle a) { return check(a, 72, Layout::WORDS); }
