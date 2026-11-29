// DESCRIPTION: Verilator: Verilog Test module
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

#include "verilated.h"

#include "vpi_user.h"

namespace {
int sample = -1;

PLI_INT32 driveInput(p_cb_data) {
    const vpiHandle drive = vpi_handle_by_name(const_cast<char*>("top.TOP.drive"), nullptr);
    if (!drive) vl_fatal(__FILE__, __LINE__, "drive", "Input port missing");
    s_vpi_value value{};
    value.format = vpiIntVal;
    value.value.integer = 1;
    vpi_put_value(drive, &value, nullptr, vpiNoDelay);
    vpi_release_handle(drive);
    return 0;
}

PLI_INT32 sampleOutput(p_cb_data) {
    const vpiHandle output = vpi_handle_by_name(const_cast<char*>("top.TOP.observed"), nullptr);
    if (!output) vl_fatal(__FILE__, __LINE__, "observed", "Output port missing");
    s_vpi_value value{};
    value.format = vpiIntVal;
    vpi_get_value(output, &value);
    sample = value.value.integer;
    vpi_release_handle(output);
    return 0;
}

void registerCallback(PLI_INT32 reason, PLI_INT32 (*callback)(p_cb_data)) {
    s_vpi_time when{};
    when.type = vpiSimTime;
    s_cb_data cb{};
    cb.reason = reason;
    cb.time = &when;
    cb.cb_rtn = callback;
    const vpiHandle handle = vpi_register_cb(&cb);
    if (!handle) vl_fatal(__FILE__, __LINE__, "", "Unable to register callback");
    vpi_release_handle(handle);
}
}  // namespace

extern "C" void schedule_write() {
    registerCallback(cbReadWriteSynch, driveInput);
    registerCallback(cbReadOnlySynch, sampleOutput);
}

extern "C" int read_only_sample() { return sample; }
