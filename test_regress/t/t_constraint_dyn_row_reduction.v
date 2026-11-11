// DESCRIPTION: Verilator: Reduce a dynamic subarray selected by a foreach index
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

class Packet;
  rand int rows[][];
  int target = 5;

  function new();
    rows = new[2];
    rows[0] = new[2];
    rows[1] = new[3];
  endfunction

  constraint values_c {
    foreach (rows[i, j]) rows[i][j] inside {[1:3]};
    foreach (rows[i]) {
      rows[i].sum() == target + i;
      rows[i].sum() with (int'(item == 2)) == 1;
    }
  }
endclass

module t;
  initial begin
    static Packet p = new;
    if (p.randomize() != 1) $stop;
    foreach (p.rows[i]) begin
      if (p.rows[i].sum() != p.target + i) $stop;
      if ((p.rows[i].sum() with (int'(item == 2))) != 1) $stop;
    end
    p.target = 20;
    if (p.randomize() != 0) $stop;
    $write("*-* All Finished *-*\n");
    $finish;
  end
endmodule
