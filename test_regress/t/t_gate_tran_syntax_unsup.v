// DESCRIPTION: Verilator: Verilog Test module
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 Antmicro Ltd
// SPDX-License-Identifier: CC0-1.0

module t;
  wire [1:0] a, b;
  tran #1 (a[0], b[0]);
  tran switches[1:0] (a, b);
  tranif0 #1 (a[0], b[0], 1'b0);
  tranif0 controlled_switches[1:0] (a, b, 2'b00);
endmodule
