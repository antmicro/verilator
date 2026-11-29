// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0
module leaf(input wire rail, input bit enable, output wire sampled);
  assign rail = enable ? 1'b1 : 1'bz;
  assign sampled = rail;
endmodule

module parent(input wire rail, input bit enable, output wire sampled);
  leaf child(rail, enable, sampled);
endmodule

module t;
  tri rail;
  bit drive_low, enable;
  wire sampled;
  assign rail = drive_low ? 1'b0 : 1'bz;
  parent p(rail, enable, sampled);
  initial begin
    drive_low = 1;
    #1;
    if (sampled !== 0) $fatal(1, "external driver");
    drive_low = 0;
    enable = 1;
    #1;
    if (rail !== 1 || sampled !== 1) $fatal(1, "internal driver");
    enable = 0;
    #1;
    if (rail !== 1'bz) $fatal(1, "release");
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
