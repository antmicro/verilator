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

#include "verilated.h"

#include "vpi_user.h"

#include <cstdio>
#include <cstdlib>

static void reportError() {
    s_vpi_error_info error{};
    if (vpi_chk_error(&error) != vpiError || !error.message) std::abort();
    std::puts(error.message);
}

static PLI_INT32 checkErrors(PLI_BYTE8*) {
    const bool fatal = Verilated::fatalOnVpiError();
    Verilated::fatalOnVpiError(false);
    const vpiHandle call = vpi_handle(vpiSysTfCall, nullptr);
    const vpiHandle args = vpi_iterate(vpiArgument, call);
    const vpiHandle literal = vpi_scan(args);
    s_vpi_value value{};
    value.format = vpiOctStrVal;
    vpi_get_value(literal, &value);
    reportError();
    if (vpi_put_value(call, &value, nullptr, vpiNoDelay)) std::abort();
    reportError();
    value.format = vpiIntVal;
    value.value.integer = 1;
    if (vpi_put_value(literal, &value, nullptr, vpiNoDelay)) std::abort();
    reportError();
    Verilated::fatalOnVpiError(fatal);
    vpi_release_handle(literal);
    vpi_release_handle(args);
    vpi_put_value(call, &value, nullptr, vpiNoDelay);
    return 0;
}
static PLI_INT32 zeroWidth(PLI_BYTE8*) { return 0; }

static void registerCalls() {
    s_vpi_systf_data data{};
    data.type = vpiSysTask;
    data.tfname = const_cast<PLI_BYTE8*>("$check_args");
    vpi_release_handle(vpi_register_systf(&data));
    data.type = vpiSysFunc;
    data.tfname = const_cast<PLI_BYTE8*>("$zero_width");
    data.sysfunctype = vpiSizedFunc;
    data.sizetf = zeroWidth;
    vpi_release_handle(vpi_register_systf(&data));
    data.tfname = const_cast<PLI_BYTE8*>("$check_vpi_errors");
    data.sysfunctype = vpiIntFunc;
    data.sizetf = nullptr;
    data.calltf = checkErrors;
    vpi_release_handle(vpi_register_systf(&data));
}

extern "C" {
void (*vlog_startup_routines[])() = {registerCalls, nullptr};
}
