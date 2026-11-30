// DESCRIPTION: Verilator: Deposit into the output selected by the HDL test
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

#include "vpi_user.h"

extern "C" int deposit_words(const char* path, int start, int count) {
    const vpiHandle object = vpi_handle_by_name(const_cast<char*>(path), nullptr);
    if (!object) return 0;
    s_vpi_vecval words[] = {{0x2d3ccafe, 0}, {0x32100f1e, 0}, {0x7654, 0},
                            {0x12340102, 0}, {0x98767432, 0}, {0xdcba, 0}};
    s_vpi_arrayvalue array{};
    array.format = vpiVectorVal;
    array.value.vectors = words;
    vpi_put_value_array(object, &array, &start, count);
    const bool success = !vpi_chk_error(nullptr);
    vpi_release_handle(object);
    return success;
}
