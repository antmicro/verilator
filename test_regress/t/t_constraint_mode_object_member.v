// DESCRIPTION: Verilator: Constraint modes belong to the object declaring the constraint
// SPDX-FileCopyrightText: 2026 Antmicro
// SPDX-License-Identifier: CC0-1.0

class LeafBase;
  rand int value;
  rand int values[];
  int length = 3;
  constraint defaults { value == 3; values.size() == length; }
endclass

class Leaf extends LeafBase;
  rand int stamp;
  static constraint shared_limit { stamp == 5; }

  function void disable_defaults(Leaf other);
    other.defaults.constraint_mode(0);
  endfunction
endclass

class Pair;
  rand Leaf left = new;
  rand Leaf right = new;
endclass

class Root;
  rand Pair p = new;
  int left_target = 2;
  int right_target = 3;
  int stamp_target = 5;
  constraint expected {
    p.left.value == left_target;
    p.right.value == right_target;
    p.left.values.size() == left_target;
    p.right.values.size() == right_target;
    p.left.stamp == stamp_target;
    p.right.stamp == stamp_target;
  }
endclass

module t;
  int calls;
  function automatic bit mode_off();
    ++calls;
    return 0;
  endfunction

  initial begin
    automatic Root r = new;
    if (r.randomize() != 0) $stop;
    r.p.constraint_mode(mode_off());
    if ($bits(r.p.left.defaults.constraint_mode()) != 32) $stop;
    if (calls != 1 || r.p.left.defaults.constraint_mode() != 1) $stop;
    r.p.right.disable_defaults(r.p.left);
    if (r.randomize() != 1) $stop;
    if (r.p.left.value != 2 || r.p.left.values.size() != 2) $stop;
    if (r.p.right.value != 3 || r.p.right.values.size() != 3) $stop;

    r.right_target = 4;
    if (r.randomize() != 0) $stop;
    r.p.right.constraint_mode(mode_off());
    if (calls != 2) $stop;
    if (r.p.left.shared_limit.constraint_mode() != 0) $stop;
    if (r.p.right.defaults.constraint_mode() != 0) $stop;
    if (r.randomize() with { p.right.value == 4; } != 1) $stop;
    if (r.p.right.values.size() != 4) $stop;

    r.constraint_mode(0);
    r.p.left.defaults.constraint_mode(1);
    if (r.randomize() != 1 || r.p.left.value != 3 || r.p.left.values.size() != 3) $stop;

    r.constraint_mode(1);
    r.left_target = 3;
    r.stamp_target = 6;
    r.p.left.shared_limit.constraint_mode(1);
    if (r.randomize() != 0) $stop;
    r.p.right.shared_limit.constraint_mode(0);
    if (r.randomize() != 1 || r.p.left.stamp != 6 || r.p.right.stamp != 6) $stop;
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
