// DESCRIPTION: Verilator: Foreach distribution draws in sibling constraint branches
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

class packet;
  rand int a[2];
  rand int b[2];
  rand bit scaled[6];
  bit mode;
  constraint values {
    // Multiplying both weights by the same factor must preserve the odds.
    // The hoisted distribution must use its own loop index for the draw.
    if (mode)
      foreach (scaled[i])
        scaled[i] dist {0 := (i % 2 == 1 ? 1024 : 1), 1 := (i % 2 == 1 ? 1024 : 1)};
    foreach (a[i]) {
      if (mode) a[i] dist {1 := 2, 2 := 1};
      else a[i] dist {3 := 1, 4 := 2};
      b[i] dist {5 := 2, 6 := 1};
    }
  }
endclass

module t;
  initial begin
    automatic packet p = new;
    int ones[2];
    repeat (64) begin
      p.mode = !p.mode;
      if (p.randomize() != 1) $fatal;
      if (p.mode) foreach (p.scaled[i]) if (p.scaled[i]) ++ones[i % 2];
      foreach (p.a[i]) begin
        if (p.mode && !(p.a[i] inside {1, 2})) $fatal;
        if (!p.mode && !(p.a[i] inside {3, 4})) $fatal;
        if (!(p.b[i] inside {5, 6})) $fatal;
      end
    end
    // 32 enabled solves with three elements of each parity.
    foreach (ones[i])
      if (!(ones[i] inside {[24:72]})) $fatal(1, "Parity %0d got %0d ones", i, ones[i]);
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
