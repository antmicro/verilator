// DESCRIPTION: Verilator: Verilog Test module
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 Wilson Snyder
// SPDX-License-Identifier: CC0-1.0

class Bus #(parameter int Host = 32, Device = Host, Lanes = Device + 1);
  static int count;
  function new();
    count++;
  endfunction
endclass

class BusFactory #(type T = Bus);
  static function T create();
    T obj = new;
    return obj;
  endfunction
endclass

class Agent #(parameter int H = 32, D = H);
  static function Bus#(H,D) create();
    return BusFactory#(Bus#(H,D))::create();
  endfunction
endclass

module t;
  localparam int unsigned Width = 33;
  initial begin
    Bus#(4) implicit_width;
    Bus#(4,4) explicit_width;
    Bus#(4,32) different_width;
    Bus#() default_bus;
    Bus#(Width) equal_widths;
    Bus#(Width,32) asymmetric;
    default_bus = Agent#()::create();
    equal_widths = Agent#(Width)::create();
    asymmetric = Agent#(Width,32)::create();
    if (Bus#(Width,Width)::count != 1 || Bus#(Width,32)::count != 1
        || Bus#()::count != 1) $stop;
    explicit_width = new;
    implicit_width = explicit_width;
    different_width = new;
    if (Bus#(4)::count != 1 || Bus#(4,32)::count != 1) $stop;
    if (Bus#(4,4,5)::count != 1 || Bus#(4,4,33)::count != 0) $stop;
    if (implicit_width != explicit_width) $stop;
    $write("*-* All Finished *-*\n");
    $finish;
  end
endmodule
