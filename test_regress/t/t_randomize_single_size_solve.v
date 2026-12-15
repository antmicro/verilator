// DESCRIPTION: Verilator: Solve size-only constraints once and randomize the resized elements.
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

class Packet;
  rand bit [15:0] values[];
  int wanted;
  constraint shape { values.size() == wanted; }
endclass

module t;
  initial begin
    automatic Packet p = new;
    bit [15:0] zeros, ones;
    for (int n = 1; n <= 6; n++) begin
      p.wanted = n;
      if (p.randomize() != 1 || p.values.size() != n) $stop;
      foreach (p.values[i]) begin
        zeros |= ~p.values[i];
        ones |= p.values[i];
      end
    end
    if (zeros != '1 || ones != '1) $stop;
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
