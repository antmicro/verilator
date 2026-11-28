// DESCRIPTION: Verilator: Schedule nonlocal accesses to outlined SystemVerilog functions
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

package model;
  int left_value=2, right_value=5;
  int inputs[$] = '{7, 11};
  class Base;
    virtual function int value(); return left_value; endfunction
  endclass
  class Derived extends Base;
    function int value(); return right_value; endfunction
  endclass
  Base receiver;
  function automatic int sample(const ref int bias);
    return receiver == null ? 0 : receiver.value()+bias;
  endfunction
endpackage
module t;
  import model::*;
  int result, next_left, next_right;
  bit clock;
  always_ff @(posedge clock) begin
    left_value <= next_left;
    right_value <= next_right;
  end
  always_comb result = sample(inputs[0]);
  initial begin
    automatic Base base=new;
    automatic Derived derived=new;
    receiver=base;
    #1;
    if(result!=9) $fatal(1,"base %0d",result);
    next_left=31; next_right=5; clock=1;
    #1;
    if(result!=38) $fatal(1,"base updated %0d",result);
    clock=0; receiver=derived;
    #1;
    if(result!=12) $fatal(1,"derived %0d",result);
    next_right=29; clock=1;
    #1;
    if(result!=36) $fatal(1,"derived updated %0d",result);
    $display("*-* All Finished *-*"); $finish;
  end
endmodule
