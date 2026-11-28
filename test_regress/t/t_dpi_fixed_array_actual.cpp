// SPDX-FileCopyrightText: 2026 Antmicro
// SPDX-License-Identifier: LGPL-3.0-only OR Artistic-2.0

#include "svdpi.h"
#include VM_PREFIX_INCLUDE_DPI

int digits(const int* values) { return 100 * values[0] + 10 * values[1] + values[2]; }

void increment(int* values) {
    for (int i = 0; i < 3; ++i) ++values[i];
}

void fill(int* values) {
    for (int i = 0; i < 3; ++i) values[i] = i + 7;
}
