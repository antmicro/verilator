// DESCRIPTION: Drive the hierarchical block test with Verilator's generated main.
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 Verilator contributors
// SPDX-License-Identifier: CC0-1.0

module t_hier_block_binary;
  bit clk;
  t dut (.clk(clk));

  initial begin
    #10 clk = 1;
    forever #5 clk = !clk;
  end
endmodule
