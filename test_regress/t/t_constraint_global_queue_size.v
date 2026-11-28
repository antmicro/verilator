// DESCRIPTION: Verilator: Verilog Test module
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

class Child;
  rand bit [5:0] rows[2][$];
  rand bit [5:0] flat[$];
  rand int unsigned count;
  int unsigned target;
  constraint desired {count == target;}
  constraint sizes {
    foreach (rows[i]) rows[i].size() == count;
    flat.size() == count;
  }
  constraint data {
    foreach (rows[i, j]) rows[i][j] == 6'(count + i + j);
    foreach (flat[j]) flat[j] == 6'(2 * count + j);
  }
endclass
class Owner;
  rand Child a, b;
  function new;
    a = new;
    b = new;
  endfunction
endclass
class Rows;
  rand byte data[2][$];
endclass

class Aliases;
  rand Rows a, b;
  int first, second;
  constraint sizes {
    a.data[0].size() == first;
    b.data[0].size() == second;
  }
endclass

module t;
  function automatic void check(Child c);
    if (c.count != c.target || c.flat.size() != c.count)
      $fatal(1, "flat target=%0d count=%0d flat=%0d", c.target, c.count, c.flat.size());
    foreach (c.rows[i]) if (c.rows[i].size() != c.count) $fatal(1, "rows");
    foreach (c.rows[i, j])
    if (c.rows[i][j] != 6'(c.count + i + j)) $fatal(1, "row data %0d", c.rows[i][j]);
    foreach (c.flat[j]) if (c.flat[j] != 6'(2 * c.count + j)) $fatal(1, "flat data");
  endfunction
  initial begin
    automatic Owner o = new;
    automatic Aliases aliases = new;
    aliases.a = new;
    aliases.b = aliases.a;
    aliases.first = 2;
    aliases.second = 2;
    if (!bit'(aliases.randomize()) || aliases.a.data[0].size() != 2) $stop;
    aliases.second = 1;
    if (aliases.randomize() != 0 || aliases.a.data[0].size() != 2) $stop;
    aliases.b = new;
    if (!bit'(aliases.randomize()) || aliases.a.data[0].size() != 2
        || aliases.b.data[0].size() != 1) $stop;
    aliases.a.rand_mode(0);
    aliases.first = 3;
    if (aliases.randomize() != 0 || aliases.a.data[0].size() != 2) $stop;
    o.a.target = 1;
    o.b.target = 3;
    if (o.randomize() != 1) $fatal(1, "first");
    check(o.a);
    check(o.b);
    o.a.target = 2;
    o.b.target = 1;
    if (o.randomize() != 1) $fatal(1, "second");
    check(o.a);
    check(o.b);
    if (o.randomize() with {
          a.count == 2;
          b.count == 1;
        } != 1)
      $fatal(1, "inline");
    check(o.a);
    check(o.b);
    o.a.rows.rand_mode(0);
    o.a.target = 3;
    if (o.randomize() != 0) $fatal(1, "frozen size");
    if (o.randomize() with {a.count == 3;} != 0) $fatal(1, "inline frozen");
    if (o.a.rows[0].size() != 2) $fatal(1, "frozen mutated");
    o.a.rows.rand_mode(1);
    o.a.sizes.constraint_mode(0);
    o.a.target = 5;
    o.b.target = 4;
    if (o.randomize() != 1) $fatal(1, "disabled constraint");
    if (o.a.rows[0].size() != 2 || o.a.flat.size() != 2) $fatal(1, "disabled sizes changed");
    check(o.b);
    $write("*-* All Finished *-*\n");
    $finish;
  end
endmodule
