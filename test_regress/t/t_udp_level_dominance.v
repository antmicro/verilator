// DESCRIPTION: Check level row priority in sequential UDPs
// SPDX-FileCopyrightText: 2026 Wilson Snyder
// SPDX-License-Identifier: CC0-1.0

primitive edge_first(q, clk, clear, hold_low);
  output q;
  reg q;
  input clk, clear, hold_low;
  table
    r ? ? : ? : 1;
    f ? ? : ? : 0;
    ? * ? : ? : -;
    ? ? * : ? : -;
    ? 1 ? : ? : 0;
    ? 0 1 : 0 : -;
  endtable
endprimitive

primitive level_first(q, clk, clear, hold_low);
  output q;
  reg q;
  input clk, clear, hold_low;
  table
    ? 1 ? : ? : 0;
    ? 0 1 : 0 : -;
    r ? ? : ? : 1;
    f ? ? : ? : 0;
    ? * ? : ? : -;
    ? ? * : ? : -;
  endtable
endprimitive

module t;
  bit clk, hold_low;
  bit clear = 1;
  wire a, b;
  edge_first ea(a, clk, clear, hold_low);
  level_first eb(b, clk, clear, hold_low);

  task automatic check(bit expected);
    #1;
    if ({a, b} !== {2{expected}}) $stop;
  endtask
  initial begin
    check(0);
    clk = 1; check(0);
    clk = 0; check(0);
    clear = 0; check(0);
    hold_low = 1; check(0);
    clk = 1; check(0);
    clk = 0; check(0);
    hold_low = 0; check(0);
    clk = 1; check(1);
    hold_low = 1; check(1);
    clk = 0; check(0);
    clk = 1; check(0);
    $write("*-* All Finished *-*\n");
    $finish;
  end
endmodule
