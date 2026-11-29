// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0
module leaf(input wire rail, input bit enable, output wire sampled);
  assign rail = enable ? 1'b1 : 1'bz;
  assign sampled = rail;
endmodule
module mid(input wire [1:0] netbus, input bit enable, output wire sampled);
  leaf child(netbus[1], enable, sampled);
endmodule
module t;
  tri [2:0] pins;
  bit enable, external_drive;
  wire sampled;
  assign pins[2] = external_drive ? 1'b0 : 1'bz;
  assign pins[1:0] = 2'b01;
  wire filler;
  assign filler = pins[1];
  mid m({pins[2], filler}, enable, sampled);
  initial begin
    external_drive = 1;
    #1;
    if (pins !== 3'b001 || sampled !== 0) $fatal(1, "external drive");
    external_drive = 0;
    enable = 1;
    #1;
    if (pins !== 3'b101 || sampled !== 1) $fatal(1, "outward drive");
    enable = 0;
    #1;
    if (pins !== 3'bz01) $fatal(1, "release");
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
