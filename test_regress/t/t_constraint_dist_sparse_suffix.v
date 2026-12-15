// DESCRIPTION: Verilator: Sparse distribution with a constrained low byte
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

class Packet;
  rand bit [15:0] value;
  bit [7:0] suffix;

  // A non-power-of-two range with a nonzero offset. Each block of 256
  // consecutive values contains exactly one candidate for any suffix.
  constraint pick {
    value dist {[16'd1:16'hffff] :/ 1};
    value[7:0] == suffix;
  }
endclass

module t;
  initial begin
    automatic Packet p = new;
    for (int i = 0; i < 4; ++i) begin
      p.suffix = 8'(i * 85);
      if (p.randomize() != 1) $stop;
      if (p.value == 0 || p.value[7:0] != p.suffix) $stop;
    end
    $write("*-* All Finished *-*\n");
    $finish;
  end
endmodule
