// DESCRIPTION: Verilator: Rebind and freeze associative-array fields of allocated objects
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

class Leaf;
  rand bit [7:0] vals[int];
  function new();
    vals[4] = 0;
  endfunction
endclass
class Parent;
  rand Leaf slots[2];
  bit [7:0] want[2];
  constraint values {
    foreach (slots[i]) slots[i].vals[4] == want[i];
  }
endclass
module t;
  initial begin
    automatic Parent p = new;
    automatic Leaf a = new;
    automatic Leaf b = new;
    p.slots = '{a,b};
    p.want = '{10,20};
    if (p.randomize() != 1 || a.vals[4] != 10 || b.vals[4] != 20) $stop;
    p.slots[1] = a;
    if (p.randomize() != 0 || a.vals[4] != 10 || b.vals[4] != 20) $stop;
    p.want[0] = 20;
    if (p.randomize() != 1 || a.vals[4] != 20 || b.vals[4] != 20) $stop;
    a.vals.rand_mode(0);
    p.want = '{30,30};
    if (p.randomize() != 0 || a.vals[4] != 20) $stop;
    a.vals.rand_mode(1);
    if (p.randomize() != 1 || a.vals[4] != 30 || b.vals[4] != 20) $stop;
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
