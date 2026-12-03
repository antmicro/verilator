// DESCRIPTION: Verilator: Initial edge direction
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

module t;
  timeunit 1ns;
  timeprecision 1ps;

  logic starts_low = 0;
  logic starts_high = 1;
  int rises_on_low;
  int falls_on_high;

  always @(posedge starts_low) rises_on_low++;
  always @(negedge starts_high) falls_on_high++;

  initial begin
    #1ns;
    $display("Startup counts %0d %0d", rises_on_low, falls_on_high);
    if (rises_on_low != 0 || falls_on_high != 0) $fatal(1, "Wrong initial edge direction");
    starts_low = 1;
    starts_high = 0;
    #1ns;
    if (rises_on_low != 1 || falls_on_high != 1) $fatal(1, "Lost subsequent edge");
    $write("*-* All Finished *-*\n");
    $finish;
  end
endmodule
