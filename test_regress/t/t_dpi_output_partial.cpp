// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: LGPL-3.0-only OR Artistic-2.0

#include "svdpi.h"
#include VM_PREFIX_INCLUDE_DPI

void read_words(int count, svLogicVecVal* a, svBitVecVal* b, svBitVecVal* c) {
    for (int i = 0; i < count; ++i) {
        a[i].aval = i + 1;
        a[i].bval = 0;
        b[i] = i + 2;
        c[i] = i + 3;
    }
}
