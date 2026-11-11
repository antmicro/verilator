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
    int favored, total;
    // Grow and shrink repeatedly. A membership-only implementation would pass
    // the range checks but choose the favored value only about half the time.
    repeat (8) for (int n = 1; n <= 6; ++n) begin
      p.count = n;
      if (p.randomize() with {
            foreach (values[i])
              if (i % 2 == 0) values[i] dist {1 := 255, 2 := 1};
              else values[i] dist {4 := 1, 5 := 255};
          } != 1) $stop;
      if (p.values.size() != n) $stop;
      foreach (p.values[i]) begin
        ++total;
        if (p.values[i] == (i % 2 == 0 ? 1 : 5)) ++favored;
        if (i % 2 == 0 && !(p.values[i] inside {1, 2})) $stop;
        if (i % 2 == 1 && !(p.values[i] inside {4, 5})) $stop;
      end
    end
    if (favored * 8 < total * 7) $fatal(1, "Favored %0d of %0d", favored, total);
    $write("*-* All Finished *-*\n");
    $finish;
  end
endmodule
