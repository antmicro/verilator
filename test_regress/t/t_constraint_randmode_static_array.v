// DESCRIPTION: Verilator: Verilog Test module
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

class Table;
  static rand bit [3:0] entries[2];
  rand bit [3:0] selected;
  bit index;
  bit [3:0] first, second;
  constraint lookup {
    entries[0] == first;
    entries[1] == second;
    selected == entries[index];
  }
endclass

module t;
  initial begin
    Table a;
    Table b;
    a = new;
    b = new;
    a.first = 3;
    a.second = 9;
    if (a.randomize() != 1) $stop;
    a.entries.rand_mode(0);
    if (b.entries.rand_mode() != 0) $stop;
    b.first = 3;
    b.second = 9;
    b.index = 1;
    if (b.randomize() != 1 || b.selected != 9) $stop;
    if (a.randomize() != 1 || a.selected != 3) $stop;
    b.entries.rand_mode(1);
    a.first = 4;
    a.second = 12;
    a.index = 1;
    if (a.randomize() != 1 || a.selected != 12) $stop;
    if (b.entries[0] != 4 || b.entries[1] != 12) $stop;
    $write("*-* All Finished *-*\n");
    $finish;
  end
endmodule
