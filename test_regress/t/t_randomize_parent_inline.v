// DESCRIPTION: Verilator: Direct randomize calls must not remove child constraints from parent solves
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 OpenAI
// SPDX-License-Identifier: CC0-1.0

class Child;
  rand bit value;
  bit expected;
  constraint fixed_value { value == expected; }
endclass

class Parent;
  rand Child child = new;
endclass

class QueueChild;
  rand bit entries[$];
  constraint fixed_size {entries.size() == 1; foreach (entries[i]) entries[i] == 1;}
endclass

class QueueParent;
  rand QueueChild child;
endclass

class OtherChild;
  rand bit value;
  constraint fixed_value { value == 0; }
endclass

class OtherParent;
  rand OtherChild child = new;
endclass

module t;
  initial begin
    Parent p;
    OtherParent q;
    OtherChild r;
    Child detached;
    QueueChild items;
    QueueParent group;
    p = new;
    q = new;
    r = q.child;

    p.child.expected = 1;
    if (p.child.randomize() != 1 || p.child.value != 1) $stop;
    if (p.randomize() with { child.value == 0; } != 0 || p.child.value != 1) $stop;
    if (p.randomize() with { child.value == 1; } != 1 || p.child.value != 1) $stop;
    p.child.fixed_value.constraint_mode(0);
    if (p.randomize() with { child.value == 0; } != 1 || p.child.value != 0) $stop;
    p.child.fixed_value.constraint_mode(1);
    if (p.randomize() with { child.value == 0; } != 0 || p.child.value != 0) $stop;
    p.child.expected = 0;
    if (p.randomize() != 1 || p.child.value != 0) $stop;

    detached = p.child;
    p.child = null;
    detached.value = 1;
    if (p.randomize() != 1 || detached.value != 1 || p.child != null) $stop;
    p.child = new;
    if (p.randomize() != 1 || p.child.value != 0 || detached.value != 1) $stop;

    items = new;
    group = new;
    if (items.randomize() != 1) $stop;
    group.child = items;
    if (group.randomize() != 1 || items.entries.size() != 1 || !items.entries[0]) $stop;
    group.child = null;
    items.entries[0] = 0;
    if (group.randomize() != 1 || items.entries.size() != 1 || items.entries[0]) $stop;

    if (r.randomize(value) != 1 || q.child.value != 0) $stop;
    if (q.randomize() with { child.value == 1; } != 0 || q.child.value != 0) $stop;

    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
