// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0
module bus_driver(input wire [1:0] pins, input bit hi, lo, output wire [1:0] seen);
  assign pins = {hi ? 1'b1 : 1'bz, lo ? 1'b1 : 1'bz};
  assign seen = pins;
endmodule
module t;
  bit hi, lo, outer;
  tri [2:0] wide;
  tri narrow, repeated;
  wire [1:0] wide_seen, narrow_seen, repeated_seen;
  assign wide[0] = outer ? 1'b0 : 1'bz;
  assign wide[2] = 1'b0;
  /* verilator lint_off WIDTHTRUNC */
  bus_driver w({wide[2], wide[1], wide[0]}, hi, lo, wide_seen);
  /* verilator lint_on WIDTHTRUNC */
  /* verilator lint_off WIDTHEXPAND */
  bus_driver n(narrow, hi, lo, narrow_seen);
  /* verilator lint_on WIDTHEXPAND */
  bus_driver r({repeated, repeated}, hi, lo, repeated_seen);
  initial begin
    #1;
    if (wide !== 3'b0zz || narrow !== 1'bz || repeated !== 1'bz
        || wide_seen !== 2'bzz || narrow_seen !== 2'bzz || repeated_seen !== 2'bzz)
      $fatal(1, "floating");
    hi = 1;
    outer = 1;
    #1;
    if (wide !== 3'b010 || wide_seen !== 2'b10 || narrow !== 1'bz || narrow_seen !== 2'b1z
        || repeated !== 1 || repeated_seen !== 2'b11) $fatal(1, "high driver");
    hi = 0;
    outer = 0;
    lo = 1;
    #1;
    if (wide !== 3'b0z1 || wide_seen !== 2'bz1 || narrow !== 1 || narrow_seen !== 2'bz1
        || repeated_seen !== 2'b11) $fatal(1, "low driver");
    lo = 0;
    #1;
    if (wide !== 3'b0zz || narrow !== 1'bz || repeated !== 1'bz) $fatal(1, "release ports");
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
