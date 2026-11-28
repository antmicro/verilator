// DESCRIPTION: Verilator: Keep overridden constraint modes on the concrete receiver
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

class Base;
  rand bit [7:0] value;
  constraint choose { value == 12; }
endclass
class Derived extends Base;
  constraint choose { value == 41; }
  rand bit [7:0] extra;
  constraint derived_only {extra == 6;}
endclass
class Tree;
  rand Base slots[3];
  bit force_slot;
  constraint forced { if (force_slot) slots[1].value == 59; }
endclass
class ChildTree extends Tree;
endclass
module t;
  initial begin
    automatic ChildTree owner = new;
    automatic Tree root_handle = owner;
    automatic Base first = new;
    automatic Derived second = new;
    Base saved;
    Base alias_handle;
    owner.slots[0] = first;
    owner.slots[1] = second;
    if (root_handle.randomize() != 1 || first.value != 12 || second.value != 41) $stop;
    owner.force_slot = 1;
    if (root_handle.randomize() != 0 || first.value != 12 || second.value != 41) $stop;
    owner.slots[1].choose.constraint_mode(0);
    if (root_handle.randomize() != 1 || first.value != 12 || second.value != 59) $stop;
    second.value.rand_mode(0);
    owner.slots[1].choose.constraint_mode(1);
    owner.force_slot = 0;
    if (root_handle.randomize() != 0 || second.value != 59) $stop;
    saved = owner.slots[1];
    owner.slots[1] = first;
    if (root_handle.randomize() != 1 || first.value != 12 || saved.value != 59) $stop;
    owner.slots[0] = null;
    owner.slots[1] = null;
    owner.slots[2] = second;
    second.value.rand_mode(1);
    if (second.randomize() != 1 || second.value != 41) $stop;
    if (root_handle.randomize() with {slots[2].value == 42;} != 0) $stop;
    if (root_handle.randomize() with {slots[2].value == 41;} != 1) $stop;
    alias_handle = second;
    alias_handle.constraint_mode(0);
    if (second.randomize() with {value == 111; extra == 21;} != 1) $stop;
    if (second.value != 111 || second.extra != 21) $stop;
    if (first.randomize() with {value == 111;} != 0) $stop;
    second.choose.constraint_mode(1);
    if (alias_handle.choose.constraint_mode() != 1) $stop;
    alias_handle.constraint_mode(1);
    if (second.randomize() != 1 || second.value != 41 || second.extra != 6) $stop;
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
