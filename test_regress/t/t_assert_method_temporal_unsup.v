// DESCRIPTION: Verilator: Verilog Test module
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 Wilson Snyder
// SPDX-License-Identifier: CC0-1.0

module t (input bit clk);
  default clocking cb @(posedge clk); endclocking

  class Checker;
    task check;
      assert property (1 |-> ##[1:3] 1);
    endtask
  endclass

  Checker c = new;
  initial c.check;
endmodule
