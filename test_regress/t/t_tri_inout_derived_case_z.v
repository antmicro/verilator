// DESCRIPTION: Verilator: Verilog Test module
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

module receiver(inout wire pin, input bit clock, bypass, output bit saved, guarded);
  wire hold = bypass ? 1'b1 : pin;
  always @(negedge clock) begin
    if (hold !== 1'bz) saved = hold;
    if (hold !== 1'bz && guarded != hold) guarded = hold;
  end
endmodule

module t;
  bit clock, enable, level, bypass;
  wire pin = enable ? level : 1'bz;
  wire saved, guarded;
  receiver dut(pin, clock, bypass, saved, guarded);

  task automatic sample(input bit expected);
    #1; clock = 1;
    #1; clock = 0;
    #1;
    if (saved !== expected || guarded !== expected)
      $fatal(1, "saved=%b guarded=%b expected=%b", saved, guarded, expected);
  endtask
  initial begin
    enable = 1;
    sample(0);
    level = 1;
    sample(1);
    enable = 0;
    sample(1);
    level = 0;
    enable = 1;
    sample(0);
    enable = 0;
    bypass = 1;
    sample(1);
    bypass = 0;
    sample(1);
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
