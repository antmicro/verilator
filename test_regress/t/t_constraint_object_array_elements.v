// DESCRIPTION: Verilator: Solve allocated object array elements in the owning randomization
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

class Leaf;
  rand byte unsigned value;
  byte unsigned want;
  constraint c { value == want; }
endclass

class PlanBase;
  rand Leaf rows[];

  function new();
    rows = new[3];
    rows[0] = new;
    rows[0].want = 2;
    rows[2] = new;
    rows[2].want = 9;
  endfunction
endclass

class Plan extends PlanBase;
endclass

class Holder;
  rand Plan plan;
  byte unsigned want;
  constraint c { plan.rows[0].value == want; }
  function new();
    plan = new;
  endfunction
endclass

class Grid;
  rand Plan plans[$];
  function new();
    Plan one = new;
    plans.push_back(one);
    plans.push_back(null);
  endfunction
endclass

class Fixed;
  rand Leaf rows[4:6];
  function new();
    rows[4] = new;
    rows[4].want = 11;
    rows[6] = new;
    rows[6].want = 25;
  endfunction
endclass

class Aliased;
  rand Leaf slots[];
  byte unsigned first, second;
  constraint c {
    slots[0].value == first;
    slots[1].value == second;
  }
  function new();
    slots = new[2];
    slots[0] = new;
    slots[1] = slots[0];
  endfunction
endclass

class LinkedElement;
  rand byte unsigned value;
  rand LinkedElement links[];
  constraint outgoing {
    foreach (links[i])
      if (links[i] != null) links[i].value == 14;
  }
endclass

module t;
  initial begin
    static Holder h = new;
    static Grid g = new;
    static Fixed f = new;
    static Aliased a = new;
    Leaf removed;
    h.want = 2;
    if (h.randomize() != 1 || h.plan.rows[0].value != 2 || h.plan.rows[2].value != 9
        || h.plan.rows[1] != null) $stop;

    h.plan.rows[2].value.rand_mode(0);
    h.plan.rows[2].want = 6;
    if (h.randomize() != 0 || h.plan.rows[2].value != 9) $stop;
    h.plan.rows[2].value.rand_mode(1);
    h.plan.rows[2].want = 9;

    h.want = 8;
    if (h.randomize() != 0 || h.plan.rows[0].value != 2) $stop;
    h.plan.rows[0].c.constraint_mode(0);
    if (h.randomize() != 1 || h.plan.rows[0].value != 8 || h.plan.rows[2].value != 9) $stop;
    h.plan.rows[0].c.constraint_mode(1);
    if (h.randomize() != 0) $stop;

    h.want = 2;
    removed = h.plan.rows[2];
    h.plan.rows = new[1](h.plan.rows);
    removed.value = 231;
    if (h.randomize() != 1 || removed.value != 231) $stop;

    if (g.randomize() != 1 || g.plans.size() != 2 || g.plans[1] != null
        || g.plans[0].rows[2].value != 9 || g.plans[0].rows[0].value != 2) $stop;
    if (f.randomize() != 1 || f.rows[4].value != 11 || f.rows[6].value != 25
        || f.rows[5] != null) $stop;
    a.slots[0].c.constraint_mode(0);
    a.first = 1;
    a.second = 1;
    if (a.randomize() != 1 || a.slots[0].value != 1) $stop;
    a.second = 2;
    if (a.randomize() != 0 || a.slots[0].value != 1) $stop;

    begin
      automatic LinkedElement root = new;
      automatic LinkedElement peer = new;
      root.links = new[1];
      root.links[0] = root;
      root.value = 91;
      if (root.randomize() with {value == 23;} != 0 || root.value != 91) $stop;
      if (root.randomize() with {value == 14;} != 1 || root.value != 14) $stop;
      root.links[0] = peer;
      if (root.randomize() with {value == 23;} != 1 || root.value != 23 || peer.value != 14) $stop;
    end

    $write("*-* All Finished *-*\n");
    $finish;
  end
endmodule
