// DESCRIPTION: Verilator: VPI access for collapsed inout test
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 Antmicro
// SPDX-License-Identifier: CC0-1.0

#include "vpi_user.h"

extern "C" int access_net(const char* name, int mode, int value) {
    const vpiHandle h = vpi_handle_by_name(const_cast<PLI_BYTE8*>(name), nullptr);
    if (!h) return -1;
    s_vpi_value v{};
    v.format = vpiIntVal;
    v.value.integer = value;
    if (mode) {
        const int flags = mode == 1 ? vpiNoDelay : mode == 2 ? vpiForceFlag : vpiReleaseFlag;
        vpi_put_value(h, &v, nullptr, flags);
    }
    vpi_get_value(h, &v);
    vpi_release_handle(h);
    return v.value.integer;
}
