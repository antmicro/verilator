// DESCRIPTION: Verilator: Verilog Test module
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 Antmicro
// SPDX-License-Identifier: CC0-1.0

class packet;
  rand int values[];
  int count;
  constraint size_c { values.size() == count; }
endclass

module t;
  initial begin
    automatic packet p = new;
    for (int n = 1; n <= 6; ++n) begin
      p.count = n;
      if (p.randomize() with {
            foreach (values[i])
              if (i % 2 == 0) values[i] dist {1 := 3, 2 := 1};
              else values[i] dist {4 := 1, 5 := 3};
          } != 1) $stop;
      if (p.values.size() != n) $stop;
      foreach (p.values[i]) begin
        if (i % 2 == 0 && !(p.values[i] inside {1, 2})) $stop;
        if (i % 2 == 1 && !(p.values[i] inside {4, 5})) $stop;
      end
    end
    $write("*-* All Finished *-*\n");
    $finish;
  end
endmodule
