// DESCRIPTION: Verilator: Verilog Test module
//
// This file ONLY is placed under the Creative Commons Public Domain, for
// any use, without warranty, 2026 by Verilator Authors.
// SPDX-FileCopyrightText: 2026 Wilson Snyder
// SPDX-License-Identifier: CC0-1.0

package model_pkg;
  class model #(int Width = 8);
    logic [Width-1:0] data;
    function int bits();
      return $bits(data);
    endfunction
  endclass
  typedef byte word_t;
endpackage

class base #(int Width = 1);
endclass

class derived #(int Width = 12) extends base #(Width);
  model_pkg::model #(.Width(Width)) mem;
  function new();
    mem = new();
  endfunction
endclass

class word_type #(type T = byte);
  typedef T word_t;
endclass

class parent #(type T = byte);
  typedef word_type#(T) model_pkg;
endclass

class middle extends parent #(shortint);
endclass

class shadow extends middle;
  model_pkg::word_t data;
  function int bits();
    return $bits(data);
  endfunction
endclass

module t;
  initial begin
    derived #(15) d;
    derived #(17) e;
    model_pkg::model #() control;
    shadow s;
    control = new();
    d = new();
    e = new();
    s = new();
    if (control.bits() != 8) $stop;
    if (d.mem.bits() != 15) $stop;
    if (e.mem.bits() != 17) $stop;
    if (s.bits() != 16) $stop;
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
