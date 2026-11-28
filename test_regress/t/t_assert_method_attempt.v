// DESCRIPTION: Verilator: Verilog Test module
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 Wilson Snyder
// SPDX-License-Identifier: CC0-1.0

module t;
  bit clk, rst;
  int cycles;
  always #5 clk = !clk;
  always @(posedge clk) cycles <= cycles + 1;
  default clocking cb @(posedge clk);
  endclocking
  default disable iff (rst);

  class Checker;
    int passes, fails, last_live, last_arg;
    task check_delayed(int value);
      assert property (disable iff (rst) 1 |=> ##1 (cycles == value))
      begin
        ++passes;
        last_live = cycles;
        last_arg = value;
      end else ++fails;
      value = 99;
    endtask
    task check_now(int value);
      assert property (cycles == value)
      begin
        ++passes;
        last_live = cycles;
        last_arg = value;
      end else ++fails;
      value = 99;
    endtask
  endclass

  Checker c = new;
  initial begin
    @(negedge clk);
    c.check_delayed(3);
    c.check_now(1);
    @(negedge clk);
    if (c.passes != 1 || c.fails != 0 || c.last_live != 2 || c.last_arg != 1) $fatal;
    // The pulse cancels a running attempt between property clocks.
    #1 rst = 1;
    #1 rst = 0;
    c.check_delayed(4);
    @(negedge clk);
    rst = 1;
    c.check_now(9);
    @(negedge clk);
    rst = 0;
    c.check_delayed(6);
    repeat (3) @(negedge clk);
    if (c.passes != 2 || c.fails != 0 || c.last_live != 7 || c.last_arg != 6)
      $fatal(1, "passes=%0d fails=%0d live=%0d arg=%0d", c.passes, c.fails, c.last_live, c.last_arg);
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
