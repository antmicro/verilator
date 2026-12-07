// DESCRIPTION: Verilator: Verilog Test module
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

module t;
  localparam int Width = 11;
  integer value;
  logic [95:0] wide_word;
  bit clk;
  int clocked;
  always #1 clk = ~clk;
  always @(posedge clk) clocked <= $fixed_word();
  initial begin
    value = int'($signed_word(13));
    if (value != -17 || $bits($signed_word(13)) != 13 || $bits($signed_word(9)) != 9) $stop;
    if ($bits($signed_word(Width + 2)) != 13) $stop;
    $observe(7, value);
    if (value != 24) $stop;
    $observe(1, value);
    if (value != -23) $stop;
    wide_word = $wide_word();
    if (wide_word !== 96'h87654321_01234567_89abcdef) $stop;
    if ($as_real(1.25) != 2.5) $stop;
    if ($fixed_word() != -3 || $bits($fixed_word()) != 32) $stop;
    if ($bits($time_word()) != 64 || $time_word() !== 64'h08070605_04030201) $stop;
    #2;
    if (clocked != -3) $stop;
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
