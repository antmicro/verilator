// DESCRIPTION: Verilator: A named event requires an explicit trigger at startup
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

module t;
  timeunit 1ns;
  timeprecision 1ps;
  event command;
  int observed;

  always @(command) observed++;
  initial begin
    #1ns;
    $display("before first command: %0d", observed);
    if (observed != 0) $fatal(1, "Named event woke before trigger");
    -> command;
    #1ns;
    if (observed != 1) $fatal(1, "Named event did not wake exactly once");
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
