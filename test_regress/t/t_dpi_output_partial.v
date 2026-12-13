// DESCRIPTION: Verilator: Initialize partially written DPI outputs
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

module t;
  // Initial output values are implementation dependent (IEEE 1800-2023 35.5.1.2).
  // Unwritten output words are cleared. Inout arguments retain their original data.
  import "DPI-C" function void read_words(input int count, output logic [127:0] a,
                                          output bit [127:0] b, inout bit [127:0] c);
  logic [127:0] a;
  bit [127:0] b;
  bit [127:0] c;
  initial begin
    for (int n = 4; n >= 0; --n) begin
      c = '1;
      read_words(n, a, b, c);
      for (int i = 0; i < 4; ++i) begin
        if (a[i*32+:32] !== (i < n ? i + 1 : 0)) $stop;
        if (b[i*32+:32] !== (i < n ? i + 2 : 0)) $stop;
        if (c[i*32+:32] !== (i < n ? i + 3 : '1)) $stop;
      end
      #1;
    end
    $write("*-* All Finished *-*\n");
    $finish;
  end
endmodule
