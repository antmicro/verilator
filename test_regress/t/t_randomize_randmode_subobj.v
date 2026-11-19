// DESCRIPTION: Verilator: Verilog Test module
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 PlanV GmbH
// SPDX-License-Identifier: CC0-1.0

// verilog_format: off
`define stop $stop
`define checkd(gotv,expv) do if ((gotv) !== (expv)) begin $write("%%Error: %s:%0d:  got=%0d exp=%0d\n", `__FILE__,`__LINE__, (gotv), (expv)); `stop; end while(0);
`define check_range(gotv,minv,maxv) do if ((gotv) < (minv) || (gotv) > (maxv)) begin $write("%%Error: %s:%0d:  got=%0d exp=%0d-%0d\n", `__FILE__,`__LINE__, (gotv), (minv), (maxv)); `stop; end while(0);
// verilog_format: on

localparam bit [64:0] VAL2_MIN = {1'b1, 64'd60};
localparam bit [64:0] VAL2_MAX = {1'b1, 64'd100};

// Test: rand_mode(0) on nested sub-object members must prevent solver
// from overwriting the variable. Previously, write_var registered the
// variable unconditionally, so the solver wrote it back even when
// rand_mode was off.

class InnerClass;
  rand bit [7:0] val1;
  rand bit [64:0] val2;
  rand bit [7:0] val3;
  constraint inner_c {
    val1 inside {[8'd10 : 8'd50]};
    val2 inside {[VAL2_MIN : VAL2_MAX]};
    val3 inside {[8'd110 : 8'd150]};
  }
  function new();
    val1 = 0;
    val2 = 0;
    val3 = 0;
  endfunction
endclass

class OuterClass;
  rand InnerClass nested;
  rand bit [7:0] outer_val;
  constraint outer_c {outer_val inside {[8'd1 : 8'd20]};}
  function new();
    nested = new();
    outer_val = 0;
  endfunction
endclass

class ArrayClass;
  rand InnerClass arr[1];  // Randomized by the solver
  rand InnerClass free[1];  // Not in any constraint
  constraint arr_c {foreach (arr[i]) arr[i].val1 > 0;}
  function new();
    arr[0] = new();
    free[0] = new();
  endfunction
endclass

class ItemClass;
  rand bit [7:0] x;
endclass

class DirectClass;
  rand bit [7:0] x;
  constraint c {x == 8'd9;}
endclass

class ToggleClass;
  rand ItemClass solved[1];  // Randomized by the solver
  rand DirectClass direct[1];  // Randomized by its own constraints
  constraint c {foreach (solved[i]) solved[i].x == 8'd7;}
  function new();
    solved[0] = new();
    direct[0] = new();
  endfunction
endclass

class StaticArrayClass;
  static rand InnerClass arr[1];
  rand bit other;
  constraint arr_c {foreach (arr[i]) arr[i].val1 == 8'd7;}
  function new();
    arr[0] = new();
  endfunction
endclass

module t;
  initial begin
    int randomize_result;
    OuterClass obj;
    obj = new;

    // Test: Normal randomize
    repeat (20) begin
      randomize_result = obj.randomize();
      `checkd(randomize_result, 1);
      `check_range(obj.nested.val1, 8'd10, 8'd50);
      `check_range(obj.nested.val2, VAL2_MIN, VAL2_MAX);
      `check_range(obj.nested.val3, 8'd110, 8'd150);
      `check_range(obj.outer_val, 8'd1, 8'd20);
    end

    // Test: rand_mode(0) on val1 -- must hold assigned value
    void'(obj.nested.val1.rand_mode(0));
    obj.nested.val1 = 8'd42;
    repeat (20) begin
      randomize_result = obj.randomize();
      `checkd(randomize_result, 1);
      `checkd(obj.nested.val1, 8'd42);
      `check_range(obj.nested.val2, VAL2_MIN, VAL2_MAX);
      `check_range(obj.nested.val3, 8'd110, 8'd150);
    end

    // Test: rand_mode(0) on val2 as well
    void'(obj.nested.val2.rand_mode(0));
    obj.nested.val2 = {1'b1, 64'd77};
    repeat (20) begin
      randomize_result = obj.randomize();
      `checkd(randomize_result, 1)
      `checkd(obj.nested.val1, 8'd42)
      `checkd(obj.nested.val2, {1'b1, 64'd77})
      `check_range(obj.nested.val3, 8'd110, 8'd150)
    end

    // Test: Re-enable both and verify randomization resumes
    void'(obj.nested.val1.rand_mode(1));
    void'(obj.nested.val2.rand_mode(1));
    obj.nested.val2 = '0;
    repeat (20) begin
      randomize_result = obj.randomize();
      `checkd(randomize_result, 1);
      `check_range(obj.nested.val1, 8'd10, 8'd50);
      `check_range(obj.nested.val2, VAL2_MIN, VAL2_MAX);
    end

    // Test: rand_mode(0) on an array of handles freezes its elements' members
    begin
      ArrayClass arrObj;
      arrObj = new;
      arrObj.arr[0].val1 = 8'd42;
      arrObj.free[0].val1 = 8'd43;
      arrObj.arr.rand_mode(0);
      arrObj.free.rand_mode(0);
      randomize_result = arrObj.randomize();
      `checkd(randomize_result, 1);
      `checkd(arrObj.arr[0].val1, 8'd42);
      `checkd(arrObj.free[0].val1, 8'd43);
    end

    // Test: rand_mode toggled between two arrays of handles on the same object
    begin
      ToggleClass tObj;
      tObj = new;
      tObj.solved[0].x = 8'd42;
      tObj.direct[0].x = 8'd43;
      tObj.direct.rand_mode(0);
      randomize_result = tObj.randomize();
      `checkd(randomize_result, 1);
      `checkd(tObj.solved[0].x, 8'd7);
      `checkd(tObj.direct[0].x, 8'd43);
      tObj.solved.rand_mode(0);
      tObj.direct.rand_mode(1);
      randomize_result = tObj.randomize();
      `checkd(randomize_result, 1);
      `checkd(tObj.solved[0].x, 8'd7);
      `checkd(tObj.direct[0].x, 8'd9);
    end

    // Test: static array of handles uses the static rand_mode, not the instance one
    begin
      StaticArrayClass sObj;
      sObj = new;
      sObj.arr[0].val1 = 8'd42;
      sObj.arr.rand_mode(1);
      sObj.other.rand_mode(0);
      randomize_result = sObj.randomize();
      `checkd(randomize_result, 1);
      `checkd(sObj.arr[0].val1, 8'd7);
    end

    $write("*-* All Finished *-*\n");
    $finish;
  end
endmodule
