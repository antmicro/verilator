// DESCRIPTION: Verilator: Verilog Test module
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 Wilson Snyder
// SPDX-License-Identifier: CC0-1.0

class Register;
  int init /* verilator public_flat_rw */;
  function new(int value);
    init = value;
  endfunction
endclass

module t;
  initial begin
    Register r;
    r = new(7);
    if (r.init != 7) $stop;
    r.init = 9;
    if (r.init != 9) $stop;
    $write("*-* All Finished *-*\n");
    $finish;
  end
endmodule
