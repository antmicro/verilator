// DESCRIPTION: Verilator: Verilog Test module
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 Antmicro
// SPDX-License-Identifier: CC0-1.0

class Base;
  static int entered;
  static int completed;
  static Base constructing;
  int value;

  function new(bit ending);
    constructing = this;
    ++entered;
    value = 23;
    if (ending) $finish;
    value = 35;
    ++completed;
  endfunction
endclass

class Child extends Base;
  static int completed_child;
  function new(bit ending);
    super.new(ending);
    ++completed_child;
  endfunction
endclass

class Holder;
  Child target;
  int result = 13;
  int result_calls;

  function int compute(bit ending);
    ++result_calls;
    if (ending) $finish;
    return result + 3;
  endfunction

  function void assign_result(bit ending);
    result = compute(ending);
    if (ending) $fatal(1, "Continued after unfinished function");
  endfunction

  function void replace_target();
    target = new(1);
    $fatal(1, "Continued after unfinished constructor");
  endfunction
endclass

module t;
  Holder holder;
  Child prior;
  Child target;

  initial begin
    holder = new;
    prior = new(0);
    target = prior;
    holder.target = prior;
    #1;
    if ($test$plusargs("RESULT")) begin
      holder.assign_result(0);
      if (holder.result != 16) $stop;
      holder.assign_result(1);
    end else if ($test$plusargs("MEMBER")) holder.replace_target();
    else target = new(1);
    $fatal(1, "Caller continued");
  end

  final begin
    if ($test$plusargs("RESULT")) begin
      if (holder.result_calls != 2 || holder.result != 16 || Base::entered != 1) $stop;
    end else begin
      if (Base::entered != 2 || Base::constructing == prior || Base::constructing.value != 23) $stop;
    end
    if (Base::completed != 1 || Child::completed_child != 1) $stop;
    if (target != prior || holder.target != prior || prior.value != 35) $stop;
    $write("*-* All Finished *-*\n");
  end
endmodule
