// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0
module bridge(inout wire left, right);
  tran link(left, right);
endmodule

module pad(inout wire a, b, c);
  wire middle;
  bridge first(a, middle);
  tran (middle, b), (b, c);
endmodule

module t;
  tri a, b, c;
  tri other_a, other_b;
  bit drive_low, drive_high, other_enable;
  assign (weak0, weak1) a = drive_low ? 1'b0 : 1'bz;
  assign c = drive_high ? 1'b1 : 1'bz;
  assign other_a = other_enable ? 1'b1 : 1'bz;
  pad dut(a, b, c);
  bridge independent(other_a, other_b);

  initial begin
    drive_low = 1;
    #1;
    if (b !== 0 || c !== 0 || dut.middle !== 0) $fatal(1, "weak forward drive");
    drive_high = 1;
    other_enable = 1;
    #1;
    if (a !== 1 || b !== 1 || dut.first.left !== 1 || other_b !== 1)
      $fatal(1, "strong reverse drive");
    drive_high = 0;
    #1;
    if (a !== 0 || b !== 0 || c !== 0 || other_b !== 1) $fatal(1, "independent instances");
    drive_low = 0;
    other_enable = 0;
    #1;
    if (a !== 1'bz || b !== 1'bz || c !== 1'bz || other_b !== 1'bz)
      $fatal(1, "floating network");
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
