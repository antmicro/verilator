// DESCRIPTION: Verilator: Verilog Test module
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

class packet;
  rand bit [3:0] x;
  bit enabled;
  constraint c {
    soft x == 9;
    if (enabled) {
      disable soft x;
      soft x inside {3, 5};
    }
    soft x inside {3, 5, 9};
  }
endclass
module t;
  initial begin
    automatic packet p = new;
    int hits[2][16];
    repeat (128) for (int j=0; j<2; ++j) begin
      p.enabled=1'(j);
      if (p.randomize() != 1) $fatal;
      hits[j][p.x]++;
    end
    $display("disabled9=%0d enabled3/5=%0d/%0d", hits[0][9],hits[1][3],hits[1][5]);
    if (hits[0][9] != 128 || hits[1][3]+hits[1][5] != 128 || hits[1][3] == 0 || hits[1][5] == 0) $fatal;
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
