// DESCRIPTION: Verilator: SystemVerilog test module
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

module monitor(input bit clk, enabled, output int reports);
  always @(posedge clk) begin
    if (enabled) check_value: assert property (0) else ++reports;
  end
endmodule

module t;
  bit clk, enabled;
  int reports;
  monitor target(clk, enabled, reports);
  initial begin
    enabled = 1;
`ifdef TEST_OFF
    $assertoff(0, target);
`else
    $assertkill(0, target);
`endif
    #1 clk = 1;
    #1 clk = 0;
    if (reports != 0) $stop;
    $asserton(0, target);
    #1 clk = 1;
    #1 clk = 0;
    if (reports != 1) $stop;
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
