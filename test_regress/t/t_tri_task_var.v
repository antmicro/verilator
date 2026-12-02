// DESCRIPTION: Verilator: Subroutine and process stores share a tristate variable
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 Wilson Snyder
// SPDX-License-Identifier: CC0-1.0

module array_drive(input bit active, output wire [3:0] value);
  assign value = active ? 4'b10zz : 4'bzzzz;
endmodule

module t;
  bit array_active;
  wire [3:0] array_value[2];
  array_drive driver0(array_active, array_value[0]);
  array_drive driver1(!array_active, array_value[1]);

  task automatic check_array(input int i, input bit driven);
    if (array_value[i][1:0] !== 2'bzz) $stop;
    if (driven ? array_value[i][3:2] !== 2'b10 : array_value[i][3:2] !== 2'bzz) $stop;
  endtask
  bit clk;
  int phase;
  logic [3:0] data;
  tri1 [3:0] pulled_up;
  tri0 [3:0] pulled_down;
  assign pulled_up = data;
  assign pulled_down = data;

  logic function_data;
  tri1 function_up;
  tri0 function_down;
  assign function_up = function_data;
  assign function_down = function_data;

  function automatic void set_function_data(input bit release_it);
    if (release_it)
      function_data = 1'bz;
    else
      function_data = 1'b1;
  endfunction

  task automatic drive(input logic [3:0] value);
    data <= value;
  endtask

  task automatic drive_high();
    data[3:2] <= 2'b01;
  endtask

  task automatic release_low();
    data[1:0] <= 2'bzz;
  endtask

  always @(posedge clk) begin
    case (phase)
      1: drive(4'b1010);
      2: drive_high();
      3: release_low();
      4: data <= 4'b0011;
      5: drive(4'b1100);
    endcase
  end

  task automatic check(input logic [3:0] up, down);
    if (pulled_up !== up || pulled_down !== down)
      $fatal(1, "phase %0d: up=%b down=%b expected %b %b", phase, pulled_up, pulled_down, up, down);
  endtask

  task automatic step();
    #1 clk = 1;
    #1 clk = 0;
  endtask

  initial begin
    data <= 'z;
    function_data = 1'b0;
    #1;
    if ({function_up, function_down} !== 2'b00) $stop;
    set_function_data(1);
    #1;
    if ({function_up, function_down} !== 2'b10) $stop;
    set_function_data(0);
    #1;
    if ({function_up, function_down} !== 2'b11) $stop;
    function_data = 1'b0;
    #1;
    if ({function_up, function_down} !== 2'b00) $stop;
    check(4'b1111, 4'b0000);
    phase = 1;
    step();
    check(4'b1010, 4'b1010);
    phase = 2;
    step();
    check(4'b0110, 4'b0110);
    phase = 3;
    step();
    check(4'b0111, 4'b0100);
    phase = 4;
    step();
    check(4'b0011, 4'b0011);
    phase = 5;
    step();
    check(4'b1100, 4'b1100);
    for (int i = 0; i < 2; ++i) begin
      array_active = 1'(i);
      #1;
      check_array(0, array_active);
      check_array(1, !array_active);
    end
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
