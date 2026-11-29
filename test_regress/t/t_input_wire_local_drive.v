// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0
module leaf(input wire rail, input bit enable, output wire sampled);
  assign rail = enable ? 1'b1 : 1'bz;
  assign sampled = rail;
endmodule

module parent(input wire rail, input bit enable, output wire sampled);
  leaf child(rail, enable, sampled);
endmodule
module selected(input wire [3:0] bus, input bit enable);
  assign bus[3:2] = enable ? 2'b10 : 2'bzz;
  assign bus[0] = enable ? 1'b1 : 1'bz;
endmodule

module t;
  tri rail;
  bit drive_low, enable;
  wire sampled;
  assign rail = drive_low ? 1'b0 : 1'bz;
  parent p(rail, enable, sampled);
  tri [3:0] bus;
  assign bus[1] = 1'b0;
  selected s(bus, enable);
  initial begin
    drive_low = 1;
    #1;
    if (sampled !== 0) $fatal(1, "external driver");
    drive_low = 0;
    enable = 1;
    #1;
    if (rail !== 1 || sampled !== 1) $fatal(1, "internal driver");
    if (bus !== 4'b1001) $fatal(1, "selected internal drivers");
    enable = 0;
    #1;
    if (rail !== 1'bz) $fatal(1, "release");
    if (bus !== 4'bzz0z) $fatal(1, "release selected drivers");
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
