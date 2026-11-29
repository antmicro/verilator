// DESCRIPTION: Verilator: Verilog Test module
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2022 Antmicro Ltd
// SPDX-License-Identifier: CC0-1.0

module t (
    input clk
);
  wire primary_is_z = 1'bz === clk;

  bit enabled;
  bit data;
  wire value = enabled ? data : 1'bz;
  wire input_is_z;
  input_probe probe (.value(value), .is_z(input_is_z));

  initial begin
    #1;
    if (primary_is_z !== 1'b0) $fatal(1, "Primary input reported high impedance");
    if (input_is_z !== 1'b1) $fatal(1, "Undriven input did not report high impedance");
    enabled = 1;
    #1;
    if (input_is_z !== 1'b0) $fatal(1, "Driven zero reported high impedance");
    data = 1;
    #1;
    if (input_is_z !== 1'b0) $fatal(1, "Driven one reported high impedance");
    enabled = 0;
    #1;
    if (input_is_z !== 1'b1) $fatal(1, "Released input did not report high impedance");
    $write("*-* All Finished *-*\n");
    $finish;
  end
endmodule

module input_probe (
    input wire value,
    output wire is_z
);
  assign is_z = 1'bz === value;
endmodule
