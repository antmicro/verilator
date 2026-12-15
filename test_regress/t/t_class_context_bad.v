// DESCRIPTION: Verilator: Verilog Test module
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 Antmicro
// SPDX-License-Identifier: CC0-1.0

// Errors on members of classes in a module with several instances: access to local and
// protected statics, unsupported references through a cell in a generate block and to a
// static from another module, unsupported static rand member

module user #(
    type T = int
);
  initial $display("%0d", T::count);
endmodule

module sub;
  int z;
endmodule

module owner;
  class C;
    static int count;
    local static int n;
    protected static function int f();
      return 1;
    endfunction
    static rand int r;
  endclass
  class X;
    function int get();
      return g.s.z;
    endfunction
  endclass
  if (1) begin : g
    sub s ();
  end
  user #(C) u ();
  initial begin
    C::n = 1;
    $display("%0d", C::f());
  end
endmodule

module t;
  owner first (), second ();
endmodule
