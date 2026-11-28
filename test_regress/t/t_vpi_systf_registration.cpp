// -*- mode: C++; c-file-style: "cc-mode" -*-
//*************************************************************************
//
// This program is free software; you can redistribute it and/or modify it
// under the terms of either the GNU Lesser General Public License Version 3
// or the Perl Artistic License Version 2.0.
// SPDX-FileCopyrightText: 2026 Antmicro
// SPDX-License-Identifier: LGPL-3.0-only OR Artistic-2.0
//
//*************************************************************************

#include "verilated.h"

#include "vpi_user.h"

#include <cstdio>
#include <cstring>

static char s_userData[] = "cookie";
static PLI_INT32 callback(PLI_BYTE8*) { return 0; }

static void registerSystfs() {
    char name[] = "$readWord";
    s_vpi_systf_data data{};
    data.type = vpiSysFunc;
    data.sysfunctype = vpiSizedSignedFunc;
    data.tfname = name;
    data.sizetf = callback;
    data.user_data = s_userData;
    vpi_release_handle(vpi_register_systf(&data));

    // Reuse the registration structure and its name buffer.
    std::strcpy(name, "$observe");
    data.type = vpiSysTask;
    data.calltf = callback;
    data.sizetf = nullptr;
    vpi_release_handle(vpi_register_systf(&data));
}

static bool reportError() {
    s_vpi_error_info info{};
    if (vpi_chk_error(&info) != vpiError || !info.message) return false;
    std::puts(info.message);
    return true;
}

static bool checkInvalidRegistration(vpiHandle iter) {
    const bool wasFatal = Verilated::fatalOnVpiError();
    Verilated::fatalOnVpiError(false);
    char invalidName[] = "missing_dollar";
    s_vpi_systf_data data{};
    data.type = vpiSysTask;
    data.tfname = invalidName;
    const vpiHandle invalid = vpi_register_systf(&data);
    const bool nameError = reportError();
    vpi_get_systf_info(iter, &data);
    const bool handleError = reportError();
    Verilated::fatalOnVpiError(wasFatal);
    return !invalid && nameError && handleError;
}

extern "C" {
void (*vlog_startup_routines[])() = {registerSystfs, nullptr};

int check_registrations() {
    int mask = 0;
    const vpiHandle iter = vpi_iterate(vpiUserSystf, nullptr);
    if (!iter || !checkInvalidRegistration(iter)) return -1;
    while (const vpiHandle obj = vpi_scan(iter)) {
        s_vpi_systf_data data{};
        vpi_get_systf_info(obj, &data);
        if (vpi_get(vpiType, obj) != vpiUserSystf || data.user_data != s_userData
            || std::strcmp(data.tfname, vpi_get_str(vpiName, obj)))
            return -1;
        if (!std::strcmp(data.tfname, "$readWord") && data.type == vpiSysFunc
            && data.sysfunctype == vpiSizedSignedFunc && data.sizetf == callback)
            mask |= 1;
        if (!std::strcmp(data.tfname, "$observe") && data.type == vpiSysTask
            && data.calltf == callback && !data.sizetf)
            mask |= 2;
        vpi_release_handle(obj);
    }
    return mask;
}
}
