// DESCRIPTION: Verilator: Traverse random fields of the allocated class in callback order
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

class Leaf;
  rand bit value;
  int pre, post;
  function void pre_randomize(); pre++; endfunction
  function void post_randomize(); post++; endfunction
endclass
virtual class Rule;
  rand bit marker;
  constraint valid { marker == 1; }
endclass
class Derived extends Rule;
  rand Leaf child;
endclass
class Owner;
  rand Rule rules[$];
  rand Leaf frozen[$];
  Leaf outside;
endclass
module t;
  initial begin
    automatic Owner owner = new;
    automatic Leaf shared = new;
    automatic Leaf excluded = new;
    automatic Derived d = new;
    automatic Derived second = new;
    automatic Rule base = d;
    d.child = shared;
    second.child = shared;
    owner.rules = {d,second,d};
    owner.frozen = {shared,excluded};
    owner.outside = excluded;
    owner.frozen.rand_mode(0);
    if (owner.randomize() != 1) $fatal;
    if (shared.pre != 1 || shared.post != 1 || excluded.pre != 0 || excluded.post != 0)
      $fatal(1,"callback counts %0d,%0d,%0d,%0d",shared.pre,shared.post,excluded.pre,excluded.post);
    if (base.randomize() with { marker == 1; } != 1 || shared.pre != 2 || shared.post != 2)
      $fatal(1, "base handle inline callbacks %0d,%0d",shared.pre,shared.post);
    owner.rules.rand_mode(0);
    if (owner.randomize() != 1 || shared.pre != 2 || shared.post != 2 || excluded.pre != 0 || excluded.post != 0)
      $fatal(1, "disabled children");
    $display("PASS dynamic child shared with frozen branch");
    $finish;
  end
endmodule
