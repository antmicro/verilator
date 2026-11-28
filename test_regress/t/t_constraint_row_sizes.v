// DESCRIPTION: Verilator: Solve constrained sizes on fixed and dynamic arrays of rows
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

class Matrix;
  rand int rows[][];
  int want;

  constraint shape_c {
    rows.size() == 2;
    foreach (rows[i]) rows[i].size() == want + i;
  }
  constraint values_c { foreach (rows[i, j]) rows[i][j] == 10 * i + j; }
endclass

class Bounded;
  rand int rows[2:4][$:4];
  int want;
  int selected;
  constraint shape_c { foreach (rows[i]) if (i == selected) rows[i].size() == want; }
endclass

class InlineOnly;
  rand int rows[][];
endclass

module t;
  initial begin
    static Matrix m = new;
    static Bounded b = new;
    static InlineOnly q = new;

    m.want = 2;
    if (m.randomize() != 1 || m.rows.size() != 2 || m.rows[1].size() != 3) $stop;
    if (m.rows[1][2] != 12) $stop;
    m.want = -1;
    if (m.randomize() != 0 || m.rows[1].size() != 3 || m.rows[1][2] != 12) $stop;
    m.rows.rand_mode(0);
    m.want = 3;
    if (m.randomize() != 0 || m.rows[0].size() != 2) $stop;
    m.rows.rand_mode(1);
    m.shape_c.constraint_mode(0);
    if (m.randomize() != 1 || m.rows[1].size() != 3) $stop;
    m.shape_c.constraint_mode(1);
    if (m.randomize() with { rows[1][3] == 13; } != 1 || m.rows[1].size() != 4) $stop;
    if (m.rows[1][3] != 13) $stop;

    if (q.randomize() with {
      rows.size() == 2;
      foreach (rows[i]) rows[i].size() == i + 2;
      foreach (rows[i, j]) rows[i][j] == i + j;
    } != 1 || q.rows[1].size() != 3 || q.rows[1][2] != 3) $stop;

    b.rows[3] = '{9, 10};
    b.selected = 2;
    b.want = 3;
    if (b.randomize() != 1 || b.rows[2].size() != 3 || b.rows[3].size() != 2
        || b.rows[4].size() != 0) $stop;
    b.selected = 4;
    b.want = 1;
    if (b.randomize() != 1 || b.rows[2].size() != 3 || b.rows[3].size() != 2
        || b.rows[4].size() != 1) $stop;
    b.want = 6;
    if (b.randomize() != 0 || b.rows[4].size() != 1) $stop;
    $write("*-* All Finished *-*\n");
    $finish;
  end
endmodule
