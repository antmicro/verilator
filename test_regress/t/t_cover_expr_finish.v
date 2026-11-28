// DESCRIPTION: Verilator: Sample completed conditions before a subsequent finish
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

module t;
  bit a, b;
  int taken;

  initial begin
    a = $test$plusargs("A");
    b = $test$plusargs("B");
    #1;
    if (a && b) ++taken;
    if (a || b) begin
      if (taken != int'($test$plusargs("A") && $test$plusargs("B"))) $stop;
      $write("*-* All Finished *-*\n");
      $finish;
    end
    $stop;
  end
endmodule
