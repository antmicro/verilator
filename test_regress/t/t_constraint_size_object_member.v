// DESCRIPTION: Verilator: Dynamic array and queue size constraints through class handles
// SPDX-FileCopyrightText: 2026 Antmicro
// SPDX-License-Identifier: CC0-1.0

class Rows;
  rand int words[];
  rand int entries[$];
  int length;

  constraint shape {
    words.size() == length;
    entries.size() == length + 1;
  }
  constraint data {
    foreach (words[i]) words[i] == length * 10 + i;
    foreach (entries[i]) entries[i] == i - length;
  }

  function void check();
    if (words.size() != length || entries.size() != length + 1) $stop;
    foreach (words[i]) if (words[i] != length * 10 + i) $stop;
    foreach (entries[i]) if (entries[i] != i - length) $stop;
  endfunction
endclass

class Table;
  rand Rows left, right;
  Rows state_rows;

  function new();
    left = new;
    right = new;
    state_rows = new;
    state_rows.words = new[3];
  endfunction
endclass

class Payload;
  rand int values[];
endclass

class Bounds;
  rand Payload p = new;
  constraint lower { p.values.size() == 2; }
  constraint upper { p.values.size() == 3; }
endclass

module t;
  initial begin
    automatic Table tbl = new;
    automatic Bounds bounds = new;
    tbl.left.length = 2;
    tbl.right.length = 4;
    if (tbl.randomize() != 1) $stop;
    tbl.left.check();
    tbl.right.check();

    tbl.left.length = 4;
    tbl.right.length = 0;
    if (tbl.randomize() with { left.words.size() == 3; } != 0) $stop;
    if (tbl.left.words.size() != 2) $stop;
    if (tbl.randomize() with { left.words.size() == 4; left.words[0] == 40; } != 1) $stop;
    tbl.left.check();
    tbl.right.check();

    if (tbl.randomize() with { state_rows.words.size() == 2; } != 0) $stop;
    if (tbl.state_rows.words.size() != 3) $stop;
    tbl.left.words.rand_mode(0);
    if (tbl.randomize() != 1) $stop;
    tbl.left.check();
    tbl.left.length = 2;
    if (tbl.randomize() != 0) $stop;
    if (tbl.left.words.size() != 4) $stop;
    tbl.left.words.rand_mode(1);
    if (tbl.randomize() != 1) $stop;
    tbl.left.check();

    bounds.lower.constraint_mode(0);
    if (bounds.randomize() != 1 || bounds.p.values.size() != 3) $stop;
    bounds.upper.constraint_mode(0);
    bounds.p.values = new[5];
    if (bounds.randomize() != 1 || bounds.p.values.size() != 5) $stop;
    bounds.lower.constraint_mode(1);
    if (bounds.randomize() != 1 || bounds.p.values.size() != 2) $stop;

    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
