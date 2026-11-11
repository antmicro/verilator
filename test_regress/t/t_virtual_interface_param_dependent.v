// DESCRIPTION: Verilator: Verilog Test module
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 Wilson Snyder
// SPDX-License-Identifier: CC0-1.0

interface bus_if #(parameter int Host = 32, Device = Host);
  logic [Device-1:0] data;
endinterface

class Store #(type T = int);
  static int count;
  static function void put();
    count++;
  endfunction
endclass

module t;
  bus_if default_bus();
  bus_if #(129) wide_bus();
  bus_if #(129, 32) narrow_bus();

  initial begin
    Store#(virtual bus_if#())::put();
    Store#(virtual bus_if#(129))::put();
    if (Store#(virtual bus_if#(129, 129))::count != 1) $stop;
    if (Store#(virtual bus_if#(129, 32))::count != 0) $stop;
    if (Store#(virtual bus_if#(32, 32))::count != 1) $stop;
    Store#(virtual bus_if#(385, 385))::put();
    if (Store#(virtual bus_if#(385))::count != 1) $stop;
    if ($bits(wide_bus.data) != 129 || $bits(narrow_bus.data) != 32) $stop;
    $write("*-* All Finished *-*\n");
    $finish;
  end
endmodule
