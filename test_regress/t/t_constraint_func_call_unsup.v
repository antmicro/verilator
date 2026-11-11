// DESCRIPTION: Verilator: Verilog Test module
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 PlanV GmbH
// SPDX-License-Identifier: CC0-1.0

class Cls;
  rand bit [7:0] x;
  rand bit [7:0] y;

  function bit [7:0] complex_func(bit [7:0] m);
    if (m > 128) begin
      repeat (2) m = {m[6:0], m[7]};
      return m;
    end
    else return m + 1;
  endfunction

  function bit [7:0] flip_lsb(bit [7:0] m);
    bit [7:0] tmp;
    tmp = m;
    tmp[0] = ~m[0];
    return tmp;
  endfunction

  constraint c {x <= complex_func(y);}
  constraint partial_write {x == flip_lsb(y);}
endclass

module t;
  Cls obj;

  initial begin
    obj = new;
    void'(obj.randomize());
  end
endmodule
