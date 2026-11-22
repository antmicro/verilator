// DESCRIPTION: Verilator: Verilog Test module
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 Wilson Snyder
// SPDX-License-Identifier: CC0-1.0

package definitions;
  localparam int MASK = 53;
endpackage

package constants;
  localparam int Extra = 4;
endpackage

package api;
  import definitions::MASK;
  export definitions::MASK;

  class helper;
    static function int value();
      import constants::Extra;
      return Extra;
    endfunction
  endclass
endpackage

package impl;
  class reader #(parameter int BIAS = 0);
    static function int get();
      import api::MASK, api::helper;
      return MASK + helper::value() + BIAS;
    endfunction
  endclass
endpackage

module consumer #(parameter int BIAS = 0) (output int value);
  typedef impl::reader#(BIAS) reader_t;
  assign value = reader_t::get();
endmodule

module middle(output int value);
  consumer #(3) c(value);
endmodule

module bridge(output int value);
  middle m(value);
endmodule

module wrapper(output int value);
  bridge b(value);
endmodule

module t;
  int deep, shallow;
  wrapper d(deep);
  consumer #(1) s(shallow);
  initial begin
    #1;
    if (deep != 60 || shallow != 58) $stop;
    $write("*-* All Finished *-*\n");
    $finish;
  end
endmodule
