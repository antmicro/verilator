// DESCRIPTION: Verilator: Resolve overloaded DPI imports using their SV signatures
//
// This file ONLY is placed under the Creative Commons Public Domain, for
// any use, without warranty, 2026 by Antmicro.
// SPDX-FileCopyrightText: 2026 Antmicro
// SPDX-License-Identifier: CC0-1.0

module t;
  import "DPI-C" function real cos(input real x);
  import "DPI-C" function real pow(input real x, input real y);

  initial begin
    if (cos(0.0) != 1.0) $stop;
    if (pow(2.0, 3.0) != 8.0) $stop;
    $write("*-* All Finished *-*\n");
    $finish;
  end
endmodule
