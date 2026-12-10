// DESCRIPTION: Verilator: Verilog Test module
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2025 Wilson Snyder
// SPDX-License-Identifier: CC0-1.0

module t;
  wire [5:0] up, dn;
  pullup (supply1) (up[0]);
  pullup (strong1) (up[1]);
  pullup (pull1) (up[2]);
  pullup (weak1) (up[3]);
  pullup (supply1, supply0) (up[4]);
  pullup (strong0, strong1) (up[5]);
  pulldown (supply0) (dn[0]);
  pulldown (strong0) (dn[1]);
  pulldown (pull0) (dn[2]);
  pulldown (weak0) (dn[3]);
  pulldown (supply0, supply1) (dn[4]);
  pulldown (strong1, strong0) (dn[5]);
  // Opposite pull and strong drivers distinguish the selected rail and strength.
  pulldown (strong0) (up[0]);
  pulldown (pull0) (up[1]);
  pulldown (weak0) (up[2]);
  pulldown (pull0) (up[3]);
  pullup (strong1) (dn[0]);
  pullup (pull1) (dn[1]);
  pullup (weak1) (dn[2]);
  pullup (pull1) (dn[3]);

  initial begin
    #1;
    if (up !== 6'b110111 || dn !== 6'b001000) $stop;
    $write("*-* All Finished *-*\n");
    $finish;
  end
endmodule
