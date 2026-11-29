// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0
module io(inout wire bias, input bit en, output wire sampled);
  assign bias = en ? 1'b1 : 1'bz;
  assign sampled = bias;
endmodule
module parent(input wire bias, input bit en, output wire sampled);
  io child(bias, en, sampled);
endmodule
module t;
  tri rail;
  bit en, drive_low;
  wire sampled;
  assign rail = drive_low ? 1'b0 : 1'bz;
  parent p(rail, en, sampled);
  initial begin
    drive_low = 1;
    #1;
    if (sampled !== 0 || rail !== 0) $fatal(1,"input drive must reach child");
    drive_low = 0;
    en = 1;
    #1;
    if (sampled !== 1 || rail !== 1) $fatal(1,"child drive must reach parent");
    en = 0;
    #1;
    if (rail !== 1'bz) $fatal(1,"child release");
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
