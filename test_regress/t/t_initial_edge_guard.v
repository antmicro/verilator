// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0
module t;
  timeunit 1ns;
  timeprecision 1ps;

  logic [1:0] data = 2'b01;
  logic enabled = 0;
  int edges, changes;

  always @(edge data[0] iff enabled) edges++;
  always @(data iff enabled) changes++;

  initial begin
    #1ns;
    $display("Guarded startup counts %0d %0d", edges, changes);
    if (edges != 0 || changes != 0) $fatal(1, "Disabled startup guard fired");
    enabled = 1;
    #1ns;
    if (edges != 0 || changes != 0) $fatal(1, "Guard transition fired");
    data[1] = 1;
    #1ns;
    if (edges != 0 || changes != 1) $fatal(1, "Upper bit change");
    data[0] = 0;
    #1ns;
    if (edges != 1 || changes != 2) $fatal(1, "Enabled edge missing");
    $write("*-* All Finished *-*\n");
    $finish;
  end
endmodule
