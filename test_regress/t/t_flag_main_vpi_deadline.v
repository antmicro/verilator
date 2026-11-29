// DESCRIPTION: Verilator: Verilog Test module
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

module t(input bit clk);
  timeunit 1ps;
  timeprecision 1ps;
  int edges;
  bit checked;

  initial begin
    #3;
    if (edges != 0) $stop;
    #5;
    if (edges != 1) $stop;
    checked = 1;
  end

  always @(posedge clk) begin
    ++edges;
    if (edges == 1 && $time != 5) $stop;
    if (edges == 2) begin
      if ($time != 13 || !checked) $stop;
      $write("*-* All Finished *-*\n");
      $finish;
    end
  end

  final begin
    if (edges != 2) $fatal(1, "Simulation ended before the last VPI clock edge");
    if ($time != 13) $fatal(1, "Simulation advanced past the HDL finish");
  end
endmodule
