// DESCRIPTION: Verilator: Verilog Test module
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 Wilson Snyder
// SPDX-License-Identifier: CC0-1.0

module t;
  bit [15:0] clocks;
  bit [15:0] observed;

  for (genvar i = 0; i < 16; ++i) begin : gen_checks
    wire sample = clocks[i];
    clocking cb @(posedge clocks[i]);
      input #0 sample;
    endclocking
    initial begin
      @(cb);
      if (!cb.sample) $stop;
    end

    assert property (@(posedge clocks[i]) !observed[i])
      observed[i] = 1;
    else $stop;
  end

  initial begin
    for (int i = 0; i < 16; ++i) begin
      #1 clocks[i] = 1;
    end
    #1;
    if (observed != '1) $stop;
    $write("*-* All Finished *-*\n");
    $finish;
  end
endmodule
