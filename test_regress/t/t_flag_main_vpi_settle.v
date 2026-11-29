// DESCRIPTION: Verilator: Verilog Test module
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

module t(input bit drive, output wire [1:0] observed);
  timeunit 1ps;
  timeprecision 1ps;

  import "DPI-C" function void schedule_write();
  import "DPI-C" function int read_only_sample();

  time changed_at;
  assign observed = {drive, ~drive};
  always @(posedge observed[1]) changed_at = $time;

  initial begin
    #5;
    schedule_write();
    #2;
    if (read_only_sample() != 2) $fatal(1, "read-only callback observed stale data");
    if (changed_at != 5) $fatal(1, "write propagated at %0t instead of 5ps", changed_at);
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
