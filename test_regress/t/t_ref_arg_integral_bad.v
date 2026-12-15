// DESCRIPTION: Verilator: Verilog Test module
//
// This file ONLY is placed under the Creative Commons Public Domain, for
// any use, without warranty, 2026 by Verilator Authors.
// SPDX-FileCopyrightText: 2026 Wilson Snyder
// SPDX-License-Identifier: CC0-1.0

module t;
  task automatic update(ref int unsigned value);
    value = 0;
  endtask

  initial begin
    bit signed [31:0] signed_arg;
    logic [31:0] four_state;
    bit [30:0] narrow;
    update(signed_arg);
    update(four_state);
    update(narrow);
  end
endmodule
