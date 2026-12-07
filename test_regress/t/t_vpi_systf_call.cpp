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

#include "vpi_user.h"

#include <cstdlib>

static vpiHandle current() { return vpi_handle(vpiSysTfCall, nullptr); }

static int getInt(vpiHandle obj) {
    s_vpi_value value{};
    value.format = vpiIntVal;
    vpi_get_value(obj, &value);
    return value.value.integer;
}
static void putInt(vpiHandle obj, int n) {
    s_vpi_value value{};
    value.format = vpiIntVal;
    value.value.integer = n;
    vpi_put_value(obj, &value, nullptr, vpiNoDelay);
}

static PLI_INT32 argumentWidth(PLI_BYTE8*) {
    const vpiHandle args = vpi_iterate(vpiArgument, current());
    return getInt(vpi_scan(args));
}
static PLI_INT32 checkSignedWord(PLI_BYTE8*) {
    const vpiHandle call = current();
    if (vpi_get(vpiType, call) != vpiSysFuncCall || !vpi_get(vpiSigned, call)
        || vpi_get(vpiSize, call) != argumentWidth(nullptr))
        std::abort();
    return 0;
}
static PLI_INT32 signedWord(PLI_BYTE8*) {
    if (vpi_get(vpiSize, current()) != argumentWidth(nullptr)) std::abort();
    putInt(current(), -17);
    return 0;
}
static PLI_INT32 observe(PLI_BYTE8*) {
    const vpiHandle args = vpi_iterate(vpiArgument, current());
    const int first = getInt(vpi_scan(args));
    const vpiHandle second = vpi_scan(args);
    const int previous = getInt(second);
    if (vpi_scan(args)) std::abort();
    putInt(second, first - previous);
    vpi_release_handle(second);
    return 0;
}
static PLI_INT32 wideSize(PLI_BYTE8*) { return 96; }
static PLI_INT32 wideWord(PLI_BYTE8*) {
    s_vpi_vecval words[3]{};
    words[0].aval = 0x89abcdef;
    words[1].aval = 0x01234567;
    words[2].aval = 0x87654321;
    s_vpi_value value{};
    value.format = vpiVectorVal;
    value.value.vector = words;
    vpi_put_value(current(), &value, nullptr, vpiNoDelay);
    return 0;
}
static PLI_INT32 realWord(PLI_BYTE8*) {
    const vpiHandle call = current();
    s_vpi_value v{};
    v.format = vpiRealVal;
    vpi_get_value(vpi_scan(vpi_iterate(vpiArgument, call)), &v);
    v.value.real *= 2;
    vpi_put_value(call, &v, nullptr, vpiNoDelay);
    return 0;
}
static PLI_INT32 fixedWord(PLI_BYTE8*) {
    putInt(current(), -3);
    return 0;
}
static PLI_INT32 timeWord(PLI_BYTE8*) {
    s_vpi_vecval words[2]{};
    words[0].aval = 0x04030201;
    words[1].aval = 0x08070605;
    s_vpi_value value{};
    value.format = vpiVectorVal;
    value.value.vector = words;
    vpi_put_value(current(), &value, nullptr, vpiNoDelay);
    return 0;
}
using Callback = PLI_INT32 (*)(PLI_BYTE8*);
static void add(const char* name, int kind, Callback call, Callback size = nullptr,
                Callback check = nullptr) {
    s_vpi_systf_data data{};
    data.type = kind ? vpiSysFunc : vpiSysTask;
    data.sysfunctype = kind;
    data.tfname = const_cast<PLI_BYTE8*>(name);
    data.calltf = call;
    data.sizetf = size;
    data.compiletf = check;
    vpi_release_handle(vpi_register_systf(&data));
}
static void registerCalls() {
    add("$signed_word", vpiSizedSignedFunc, signedWord, argumentWidth, checkSignedWord);
    add("$observe", 0, observe);
    add("$wide_word", vpiSizedFunc, wideWord, wideSize);
    add("$as_real", vpiRealFunc, realWord);
    add("$time_word", vpiTimeFunc, timeWord);
    add("$fixed_word", vpiIntFunc, fixedWord);
}
extern "C" {
void (*vlog_startup_routines[])() = {registerCalls, nullptr};
}
