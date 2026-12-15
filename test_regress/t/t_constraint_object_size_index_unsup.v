// DESCRIPTION: Verilator: Size constraints on an indexed array of class handles
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

class Item;
  rand int values[];
endclass

class Group;
  rand Item items[2];
  rand bit pick;
  bit selected;

  function new();
    foreach (items[i]) items[i] = new;
  endfunction
endclass

module t;
  initial begin
    automatic Group g = new;
    int ok;
    g.items[0].values = new[1];
    g.items[1].values = new[2];
`ifdef RANDOM_INDEX
    ok = g.randomize() with {items[pick].values.size() == 3;};
    if (ok != 1 || g.items[g.pick].values.size() != 3) $stop;
`else
    g.selected = 1;
    ok = g.randomize() with {items[selected].values.size() == 3;};
    if (ok != 1 || g.items[0].values.size() != 1 || g.items[1].values.size() != 3) $stop;
    g.selected = 0;
    ok = g.randomize() with {items[selected].values.size() == 4;};
    if (ok != 1 || g.items[0].values.size() != 4 || g.items[1].values.size() != 3) $stop;
`endif
    $write("*-* All Finished *-*\n");
    $finish;
  end
endmodule
