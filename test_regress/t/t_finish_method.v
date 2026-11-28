// DESCRIPTION: Verilator: Stop executing callers after $finish in a class method
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 Wilson Snyder
// SPDX-License-Identifier: CC0-1.0

// verilog_format: off
`define stop $stop
`define checkd(gotv,expv) do if ((gotv) !== (expv)) begin $write("%%Error: %s:%0d:  got=%0d exp=%0d\n", `__FILE__,`__LINE__, (gotv), (expv)); `stop; end while(0);
// verilog_format: on

class Base;
  virtual function bit check(bit terminate);
    return 0;
  endfunction
endclass

class Child extends Base;
  int calls;
  function bit check(bit terminate);
    return check_now(terminate);
  endfunction

  // A wait expression can call a non-virtual method.
  function bit check_now(bit terminate);
    ++calls;
    if (terminate) begin
      $finish;
      ++calls;
    end
    return 1;
  endfunction
endclass

module t;
  Child child;
  Base obj;
  int count;
  bit result = 1;
  int output_value = 7;
  int inout_value = 11;

  task automatic check(bit terminate);
    if (obj.check(terminate)) ++count;
    ++count;
  endtask

  task automatic check_outputs(bit terminate, output int out_arg, inout int inout_arg);
    out_arg = 8;
    ++inout_arg;
    if (obj.check(terminate)) ++count;
  endtask

  initial begin
    child = new;
    obj = child;
    check(0);
    #1;
    if ($test$plusargs("WAIT")) begin
      wait (child.check_now(1)) ++count;
    end else if ($test$plusargs("FORK")) begin
      fork
        begin
          check(1);
          ++count;
        end
      join
    end else if ($test$plusargs("OUTARGS")) begin
      check_outputs(1, output_value, inout_value);
    end else if ($test$plusargs("ASSIGN")) begin
      result = obj.check(1);
    end else begin
      check(1);
    end
    ++count;
  end

  final begin
    `checkd(child.calls, 2);
    `checkd(count, 2);
    `checkd(result, 1'b1);
    `checkd(output_value, 7);
    `checkd(inout_value, 11);
    // The virtual method remains callable from a final procedure.
    `checkd(obj.check(0), 1);
    `checkd(child.calls, 3);
    $write("*-* All Finished *-*\n");
  end
endmodule
