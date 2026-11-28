// DESCRIPTION: Verilator: Verilog Test module
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 Antmicro
// SPDX-License-Identifier: CC0-1.0

module t;
  import "DPI-C" context function int check_registrations();
  initial begin
    if (check_registrations() != 3) $stop;
    $write("*-* All Finished *-*\n");
    $finish;
  end
endmodule
