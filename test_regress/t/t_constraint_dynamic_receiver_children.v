// DESCRIPTION: Verilator: Child constraints of a dynamically selected randomize receiver
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

class Leaf;
  rand bit [3:0] value;
  rand byte bytes[];
  int pre_calls, post_calls;
  function void pre_randomize(); ++pre_calls; endfunction
  function void post_randomize(); ++post_calls; endfunction
  constraint limit { value inside {[2:4]}; }
  constraint payload {
    bytes.size() == int'(value);
    foreach (bytes[i]) bytes[i] == 7;
  }
endclass

class Base;
  rand bit [3:0] selected;
  constraint nonzero { selected != 0; }
endclass

class WithChildren extends Base;
  rand Leaf scalar;
  rand Leaf lanes[2];
  int pre_calls, post_calls;

  constraint links {
    scalar.value == selected;
    foreach (lanes[i]) lanes[i].value == selected;
  }

  function void pre_randomize();
    ++pre_calls;
    if (scalar == null) begin
      scalar = new;
      foreach (lanes[i]) lanes[i] = new;
    end
  endfunction

  function void post_randomize();
    ++post_calls;
    if (scalar.pre_calls != pre_calls || scalar.post_calls != post_calls) $stop;
    if (scalar.bytes.size() != int'(selected)) $stop;
    foreach (lanes[i]) begin
      if (lanes[i].bytes.size() != int'(selected)) $stop;
      foreach (lanes[i].bytes[j])
        if (lanes[i].bytes[j] != 7) $stop;
    end
  endfunction
endclass

class Grandchild extends WithChildren;
  rand Leaf extra;
  constraint nonzero { selected == 4; }
  constraint match_extra { extra.value == selected; }

  function new(); extra = new; endfunction
endclass

class Caller;
  bit [3:0] expected;
  function int solve_value(Base arg, bit [3:0] offset);
    return arg.randomize() with { selected == local::expected + local::offset; };
  endfunction
endclass

class Sibling extends Base;
  constraint own { selected == 9; }
endclass

class Node;
  bit enabled;
  rand bit [3:0] value;
endclass
typedef class Right;
class Left extends Node;
  rand Right links[];
  extern constraint link_value;
endclass
class Right extends Node;
  rand Left links[];
  constraint link_value { if (enabled) links[0].value == 9; }
endclass
constraint Left::link_value { if (enabled) links[0].value == 3; }
class Tree extends Base;
  rand Node child;
endclass

module t;
  initial begin
    automatic WithChildren child = new;
    automatic Sibling sibling = new;
    automatic Grandchild grand = new;
    automatic Caller caller = new;
    automatic Base target = child;
    if (target.randomize() with { selected == 3; } != 1) $stop;
    if (child.pre_calls != 1 || child.post_calls != 1) $stop;
    if (target.randomize() with { selected == 9; } != 0) $stop;
    if (child.pre_calls != 2 || child.post_calls != 1) $stop;
    child.scalar.limit.constraint_mode(0);
    child.lanes[0].limit.constraint_mode(0);
    if (target.randomize() with { selected == 9; } != 0) $stop;
    child.lanes[1].limit.constraint_mode(0);
    if (target.randomize() with { selected == 9; } != 1) $stop;
    child.lanes[0].limit.constraint_mode(1);
    if (target.randomize() != 1) $stop;
    if (!(target.selected inside {[2:4]})) $stop;
    if (target.randomize() with { selected == 0; } != 0) $stop;
    if (child.pre_calls != 6 || child.post_calls != 3) $stop;
    target = grand;
    caller.expected = 3;
    if (caller.solve_value(target, 1) != 1) $stop;
    if (grand.extra.bytes.size() != 4 || grand.scalar.bytes.size() != 4) $stop;
    if (caller.solve_value(target, 0) != 0) $stop;
    begin
      automatic Tree tree = new;
      automatic Node plain = new;
      automatic Left left_node = new;
      automatic Right right_node = new;
      target = tree;
      if (target.randomize() with { selected == 1; } != 1) $stop;
      if (tree.child != null) $stop;
      tree.child = plain;
      if (target.randomize() with { selected == 1; } != 1) $stop;
      left_node.enabled = 1;
      left_node.links = new[1];
      left_node.links[0] = right_node;
      tree.child = left_node;
      if (target.randomize() with { selected == 1; } != 1) $stop;
      if (right_node.value != 3 || right_node.links.size() != 0) $stop;
      right_node.links = new[1];
      right_node.links[0] = left_node;
      if (target.randomize() with { selected == 1; } != 1) $stop;
      if (right_node.value != 3) $stop;
      tree.child = plain;
      if (target.randomize() with { selected == 1; } != 1) $stop;
    end
    target = sibling;
    if (target.randomize() with { selected == 9; } != 1) $stop;
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
