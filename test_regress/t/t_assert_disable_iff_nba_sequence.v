// DESCRIPTION: Verilator: Check disable iff across NBA updates and between clocks with matchable sequences
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 Wilson Snyder
// SPDX-License-Identifier: CC0-1.0

module t;
  timeunit 1ns;
  timeprecision 1ps;
  bit clk, pulse, response;
  bit reset = 1;
  int edge_number;
  bit [12:0] passed, failed, delayed, single_match, delayed_match;

  always #1 clk = !clk;
  always @(posedge clk) begin
    reset <= edge_number inside {2, 3, 4, 9};
    edge_number <= edge_number + 1;
  end

  default clocking @(posedge clk);
  endclocking
  default disable iff (reset || pulse);

  assert property (1 |=> 1) passed[int'($time) / 2] = 1;
  assert property (1 |=> response) single_match[int'($time) / 2] = 1;
  else failed[int'($time) / 2] = 1;
  assert property (1 |-> ##2 response) delayed_match[int'($time) / 2] = 1;
  else delayed[int'($time) / 2] = 1;

  initial begin
    // Abort the pending attempts between clock edges eight and nine.
    #16;
    pulse = 1;
    #0.25;
    pulse = 0;
    #7.75;
    // Both sequences have a real match on the final sampled edge.
    response = 1;
    #2;
    if (passed != 13'h18c2 || failed != 13'h08c2 || delayed != 13'h0080
        || single_match != 13'h1000 || delayed_match != 13'h1000) begin
      $fatal(1, "passed=%h failed=%h delayed=%h", passed, failed, delayed);
    end
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
