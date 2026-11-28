// DESCRIPTION: Verilator: Nested randomization callbacks on cyclic arrays of class handles
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

// Each object references the other through a random array. Each randomize call must enforce the
// root's constraint and visit both objects' pre/post callbacks exactly once.

// verilog_format: off
`define stop $stop
`define checkd(gotv,expv) do if ((gotv) !== (expv)) begin $write("%%Error: %s:%0d:  got=%0d exp=%0d\n", `__FILE__, `__LINE__, (gotv), (expv)); `stop; end while(0);
// verilog_format: on

class Counted;
  int pres, posts;
  bit enabled;
  rand bit [3:0] value;

  function void pre_randomize();
    pres++;
  endfunction

  function void post_randomize();
    posts++;
  endfunction
endclass

typedef class Right;

class Left extends Counted;
  rand Right links[];
  extern constraint link_value;
endclass

class Right extends Counted;
  rand Left links[];
  constraint link_value {if (enabled) links[0].value == 9;}
endclass

constraint Left::link_value {if (enabled) links[0].value == 3;}

class RuleBase;
  rand bit marker;
  constraint marked { marker == 1; }
endclass

class RuleWithChild extends RuleBase;
  rand Counted child;
endclass

class RuleOwner;
  rand RuleBase rules[$];
  rand Counted frozen[$];
endclass

module t;
  initial begin
    automatic Left left_obj = new;
    automatic Right right_obj = new;
    int ok;
    left_obj.links = new[1];
    left_obj.links[0] = right_obj;
    right_obj.links = new[1];
    right_obj.links[0] = left_obj;

    left_obj.enabled = 1;
    for (int count = 1; count <= 2; count++) begin
      right_obj.value = 0;
      ok = left_obj.randomize();
      `checkd(ok, 1);
      `checkd(right_obj.value, 3);
      `checkd(left_obj.pres, count);
      `checkd(left_obj.posts, count);
      `checkd(right_obj.pres, count);
      `checkd(right_obj.posts, count);
    end
    begin
      automatic RuleOwner owner = new;
      automatic Counted shared = new;
      automatic Counted excluded = new;
      automatic RuleWithChild first = new;
      automatic RuleWithChild second = new;
      automatic RuleBase base = first;
      first.child = shared;
      second.child = shared;
      owner.rules = {first, second, first};
      owner.frozen = {shared, excluded};
      owner.frozen.rand_mode(0);
      ok = owner.randomize();
      `checkd(ok, 1);
      `checkd(shared.pres, 1);
      `checkd(shared.posts, 1);
      `checkd(excluded.pres, 0);
      `checkd(excluded.posts, 0);
      ok = base.randomize() with { marker == 1; };
      `checkd(ok, 1);
      `checkd(shared.pres, 2);
      `checkd(shared.posts, 2);
    end
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
