// DESCRIPTION: Verilator: Verilog Test module
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

#include "verilated.h"

#include "vpi_user.h"

namespace {
PLI_INT32 toggleClock(p_cb_data);
void scheduleClock(unsigned delay) {
    s_vpi_time when{};
    when.type = vpiSimTime;
    when.low = delay;
    s_cb_data cb{};
    cb.reason = cbAfterDelay;
    cb.cb_rtn = toggleClock;
    cb.time = &when;
    const vpiHandle handle = vpi_register_cb(&cb);
    if (!handle) vl_fatal(__FILE__, __LINE__, "clock", "Unable to register clock edge");
    vpi_release_handle(handle);
}

PLI_INT32 toggleClock(p_cb_data) {
    static unsigned transitions = 0;
    const vpiHandle clock = vpi_handle_by_name(const_cast<char*>("top.TOP.clk"), nullptr);
    if (!clock) vl_fatal(__FILE__, __LINE__, "clock", "Top-level clock port missing");
    s_vpi_value value{};
    value.format = vpiIntVal;
    value.value.integer = ++transitions & 1;
    vpi_put_value(clock, &value, nullptr, vpiNoDelay);
    vpi_release_handle(clock);
    // One more callback remains queued when the HDL finishes at 13ps.
    if (transitions < 4) scheduleClock(4);
    return 0;
}

void startClock() { scheduleClock(5); }
}  // namespace

extern "C" {
void (*vlog_startup_routines[])() = {startClock, nullptr};
}
