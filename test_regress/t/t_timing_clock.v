// DESCRIPTION: Verilator: Clock for delay and gate timing tests
//
// This file ONLY is placed under The Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

module t_timing_clock;
  timeunit 1ns;
  timeprecision 1ns;
  bit clk;
  always #100 clk = !clk;
  t dut (.clk(clk));
endmodule
