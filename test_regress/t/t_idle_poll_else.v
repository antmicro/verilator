// DESCRIPTION: Verilator: Fixed-period idle polling in the else arm
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 Wilson Snyder
// SPDX-License-Identifier: CC0-1.0

module t;
  timeunit 1fs;
  timeprecision 1fs;

  bit enable;
  wire [1:0] clk, armed;
  int rises[2];
  time last_rise[2];

  // Both idle arms are selected by a low enable. The second loop
  // has a common delay that the compiler may move outside the if.
  for (genvar n = 0; n < 2; ++n) begin
    bit clock_state, armed_state;
    assign clk[n] = clock_state;
    assign armed[n] = armed_state;
    always begin
      if (enable) begin
        clock_state = armed_state;
        armed_state = 0;
        if (n == 0) #3ps;
      end else begin
        clock_state = 0;
        armed_state = 1;
        if (n == 0) #1ps;
      end
      if (n == 1) #1ps;
    end
    always @(posedge clk[n]) begin
      rises[n]++;
      last_rise[n] = $time;
    end
  end

  initial begin
    #20000100fs; enable = 1;
    #800fs; enable = 0;
    #200fs;
    if (rises[0] != 0 || rises[1] != 0) $fatal(1, "sampled an off-grid pulse");
    enable = 1;
    #1000fs;
    for (int n = 0; n < 2; ++n) begin
      if (rises[n] != 1 || last_rise[n] != 20002000) $fatal(1, "wrong release time");
    end
    enable = 0;
    #3200fs;
    if (clk != 0 || armed != 3) $fatal(1, "did not return to idle");
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
