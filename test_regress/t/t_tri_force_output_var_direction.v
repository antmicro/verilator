// DESCRIPTION: Verilator: Verilog Test module
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

// A variable output retains its directional assignment.
module source(output var logic bit_out, input bit value, enable);
  always @(value) bit_out = value;
  always @(posedge enable) force bit_out = 1'b1;
  always @(negedge enable) release bit_out;
endmodule

module t;
  wire pin;
  bit enable, value;
  source u(pin, value, enable);
  initial begin
    #1;
    force pin = 1'b1;
    #1;
    if (u.bit_out !== 1'b0 || pin !== 1'b1) $fatal(1, "parent force changed the child variable");
    release pin;
    #1;
    enable = 1;
    #1;
    if (pin !== 1 || u.bit_out !== 1) $fatal(1, "child output did not drive parent");
    enable = 0;
    value = 1;
    #1;
    value = 0;
    #1;
    if (pin !== 0) $fatal(1, "assignment after release");
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
