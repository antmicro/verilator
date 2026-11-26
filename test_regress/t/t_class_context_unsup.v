// DESCRIPTION: Verilator: Verilog Test module
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 Antmicro
// SPDX-License-Identifier: CC0-1.0

// 'new' of a class in a module with several instances, outside the module

module owner;
  int value;
  class C;
    function int get();
      return value;
    endfunction
  endclass
  C obj;
endmodule

module t;
  owner first (), second ();
  typedef type(first.obj) class_t;
  class_t obj;
  initial obj = new;
endmodule
