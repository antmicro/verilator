// DESCRIPTION: Verilator: Verilog Test module
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

`timescale 1ns/1ps
module timing_cell(input clk);
  bit width_notifier, period_notifier;
  specify
    $width(posedge clk, 3, 0, width_notifier);
    $period(posedge clk, 5, period_notifier);
  endspecify
endmodule

module t;
  bit clk, bad;
  int passes, fails;
  timing_cell cell_under_test(clk);

  assert property (@(posedge clk) !bad) passes++;
  else fails++;

  initial begin
    bit expect_checks;
    expect_checks = !$test$plusargs("expect_no_checks");
    #2 clk = 1;
    #2 clk = 0;  // 2 ns high, below 3 ns
    bad = 1;
    #1 clk = 1;  // 3 ns period, below 5 ns
    #1;
    $display("time=%0d width=%0d period=%0d passes=%0d fails=%0d", $time,
             cell_under_test.width_notifier, cell_under_test.period_notifier, passes, fails);
    if ($time != 6 || passes != 1 || fails != 1) $stop;
    if (cell_under_test.width_notifier !== expect_checks
        || cell_under_test.period_notifier !== expect_checks) $stop;
    $write("*-* All Finished *-*\n");
    $finish;
  end
endmodule
