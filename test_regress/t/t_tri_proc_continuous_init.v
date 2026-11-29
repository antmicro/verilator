// DESCRIPTION: Verilator: Verilog Test module
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

module t;
  reg [1:0] a = 'z, b = 'z;
  bit [3:0] data;
  bit select_value, store;
  tri1 [3:0] pulled_up;
  tri0 [3:0] pulled_down;
  assign pulled_up = {a, b};
  assign pulled_down = {a, b};

  always @(posedge store) {a, b} = 4'b0011;

  task automatic check_bus(input bit [3:0] up, down);
    #1;
    if (pulled_up !== up || pulled_down !== down)
      $fatal(1, "Expected %b/%b, got %b/%b", up, down, pulled_up, pulled_down);
  endtask

  initial begin
    check_bus(4'b1111, 4'b0000);
    store = 1;
    check_bus(4'b0011, 4'b0011);
    store = 0;
    assign {a, b} = data;
    check_bus(4'b0000, 4'b0000);
    store = 1;
    check_bus(4'b0000, 4'b0000);
    data = 4'b1010;
    check_bus(4'b1010, 4'b1010);
    store = 0;
    assign {a, b} = select_value ? 4'b10zz : 4'bz1z0;
    check_bus(4'b1110, 4'b0100);
    select_value = 1;
    check_bus(4'b1011, 4'b1000);
    deassign {a, b};
    select_value = 0;
    check_bus(4'b1011, 4'b1000);
    store = 1;
    check_bus(4'b0011, 4'b0011);
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
