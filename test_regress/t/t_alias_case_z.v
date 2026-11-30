// DESCRIPTION: Verilator: Verilog Test module
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

module t;
  bit level;
  wire a = level, b, c;
  alias a = b = c;
  wire empty_a, empty_b;
  alias empty_a = empty_b;
  wire [3:0] lane_a, lane_b;
  alias lane_a = lane_b;
  assign lane_a[0] = level;
  assign lane_b[2] = !level;
  wire [1:0] indexed, view;
  alias indexed = view;
  assign indexed[level] = 1'b0;

  initial begin
    #1;
    if (a === 'z || b === 'z || c === 'z || c !== 1'b0) $fatal(1, "driven alias");
    if (empty_a !== 'z || empty_b !== 'z) $fatal(1, "undriven alias");
    if (lane_a !== 4'bz1z0 || lane_b !== 4'bz1z0) $fatal(1, "partitioned drivers");
    if (view !== 2'bz0) $fatal(1, "indexed zero");
    level = 1;
    #1;
    if (b === 'z || c !== 1'b1) $fatal(1, "driven one");
    if (lane_a !== 4'bz0z1 || lane_b !== 4'bz0z1) $fatal(1, "partitioned one");
    if (view !== 2'b0z) $fatal(1, "indexed one");
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
