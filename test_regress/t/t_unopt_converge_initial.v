// DESCRIPTION: Verilator: Verilog Test module
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2007 Wilson Snyder
// SPDX-License-Identifier: CC0-1.0

module t (  /*AUTOARG*/
    // Outputs
    x,
    // Inputs
    clk
);

`ifdef ALLOW_UNOPT
  /*verilator lint_off UNOPTFLAT*/
`endif

  input clk;
  output [31:0] x;  // Avoid eliminating x

  wire [31:0] x;
  assign x = x ^ $random;

endmodule
