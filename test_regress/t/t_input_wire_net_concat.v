// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0
module leaf(input wire rail, input bit enable, output wire sampled);
  assign rail = enable ? 1'b1 : 1'bz;
  assign sampled = rail;
endmodule
module mid(input wire [1:0] netbus, input bit enable, output wire sampled);
  leaf child(netbus[1], enable, sampled);
endmodule
module bus_driver(input wire [1:0] pins, input bit hi, lo, output wire [1:0] seen);
  assign pins = {hi ? 1'b1 : 1'bz, lo ? 1'b1 : 1'bz};
  assign seen = pins;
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
  bit hi, lo;
  tri [2:0] wide;
  tri narrow, repeated;
  wire [1:0] narrow_seen, repeated_seen;
  assign wide[2] = 1'b0;
  /* verilator lint_off WIDTHTRUNC */
  bus_driver w({wide[2], wide[1], wide[0]}, hi, lo, );
  /* verilator lint_on WIDTHTRUNC */
  /* verilator lint_off WIDTHEXPAND */
  bus_driver n(narrow, hi, lo, narrow_seen);
  /* verilator lint_on WIDTHEXPAND */
  bus_driver r({repeated, repeated}, hi, lo, repeated_seen);
  initial begin
    external_drive = 1;
    #1;
    if (pins !== 3'b001 || sampled !== 0) $fatal(1, "external drive");
    if (wide !== 3'b0zz || narrow !== 1'bz || repeated !== 1'bz) $fatal(1, "floating");
    external_drive = 0;
    enable = 1;
    hi = 1;
    #1;
    if (pins !== 3'b101 || sampled !== 1) $fatal(1, "outward drive");
    if (wide !== 3'b01z || narrow !== 1'bz || narrow_seen[1] !== 1
        || repeated !== 1 || repeated_seen !== 2'b11) $fatal(1, "high driver");
    enable = 0;
    hi = 0;
    lo = 1;
    #1;
    if (pins !== 3'bz01) $fatal(1, "release");
    if (wide !== 3'b0z1 || narrow !== 1 || narrow_seen[0] !== 1
        || repeated_seen !== 2'b11) $fatal(1, "low driver");
    lo = 0;
    #1;
    if (wide !== 3'b0zz || narrow !== 1'bz || repeated !== 1'bz) $fatal(1, "release ports");
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
