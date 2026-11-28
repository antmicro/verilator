// DESCRIPTION: Verilator: Joint constraints on an inherited array of random class handles
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

// The owner fixes a different input for each child. The same solve must enforce each
// child's input/output rule and its concrete type's mask. Disabling one child's rule
// must make an otherwise contradictory owner constraint satisfiable for that child.

// verilog_format: off
`define stop $stop
`define checkd(gotv,expv) do if ((gotv) !== (expv)) begin $write("%%Error: %s:%0d:  got=%0d exp=%0d\n", `__FILE__, `__LINE__, (gotv), (expv)); `stop; end while(0);
// verilog_format: on

class Item;
  rand byte unsigned value, result, mask;
  constraint select_mask {mask == 8'ha6;}
  constraint relation {result == (value ^ mask);}
endclass

class Other extends Item;
  constraint select_mask {mask == 8'h57;}
endclass

class Leaf extends Other;
  rand byte unsigned local_mask;
  constraint select_mask { local_mask == 8'hf3; mask == local_mask; }
endclass

class Base;
  rand Item items[];
endclass

class Group extends Base;
  bit force_result;
  constraint inputs {
    foreach (items[i]) items[i].value == 8'(16 + i);
    if (force_result) items[1].result == 8'hc1;
  }
  function new;
    Other other = new;
    items = new[2];
    items[0] = new;
    items[1] = other;
  endfunction
endclass

module t;
  initial begin
    automatic Group group = new;
    int ok;
    ok = group.randomize();
    `checkd(ok, 1);
    `checkd(group.items[0].value, 8'h10);
    `checkd(group.items[1].value, 8'h11);
    `checkd(group.items[0].result, 8'hb6);
    `checkd(group.items[1].result, 8'h46);

    group.force_result = 1;
    ok = group.randomize();
    `checkd(ok, 0);
    group.items[1].relation.constraint_mode(0);
    ok = group.randomize();
    `checkd(ok, 1);
    `checkd(group.items[0].result, 8'hb6);
    `checkd(group.items[1].result, 8'hc1);
    `checkd(group.items[1].mask, 8'h57);
    begin
      automatic Leaf leaf = new;
      group.force_result = 0;
      group.items[1] = leaf;
      ok = group.randomize();
      `checkd(ok, 1);
      `checkd(leaf.mask, 8'hf3);
      `checkd(leaf.local_mask, 8'hf3);
      `checkd(leaf.result, 8'he2);
    end
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
