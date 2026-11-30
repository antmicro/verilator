// DESCRIPTION: Verilator: Verilog Test module
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

module bridge(input logic [7:0] data_i, output wire [7:0] data_o);
  assign data_o = data_i;
endmodule

module t;
  bit [7:0] data;
  wire [7:0] seen;
  wire [7:0] other;
  wire [7:0] connected;

  bridge dut(.data_i(), .data_o(seen));
  bridge idle(.data_i(), .data_o(other));
  bridge driven(.data_i(8'h96), .data_o(connected));

  initial begin
    #1;
    if (seen !== 8'hzz || other !== 8'hzz || connected !== 8'h96) $stop;
    data = 8'ha5;
    force dut.data_i = data;
    #1;
    if (seen !== 8'ha5 || other !== 8'hzz || connected !== 8'h96) $stop;
    data = 8'h3c;
    #1;
    if (seen !== 8'h3c) $stop;
    release dut.data_i;
    #1;
    if (seen !== 8'hzz) $stop;
    force dut.data_i[3:0] = data[3:0];
    #1;
    if (seen !== 8'hzc) $stop;
    release dut.data_i[3:0];
    #1;
    if (seen !== 8'hzz || other !== 8'hzz || connected !== 8'h96) $stop;
    $write("*-* All Finished *-*\n");
    $finish;
  end
endmodule
