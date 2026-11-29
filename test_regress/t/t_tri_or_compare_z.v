// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0
module t;
  bit drive_a, drive_b;
  tri a, b;
  assign a = drive_a ? 1'b0 : 1'bz;
  assign b = drive_b ? 1'b1 : 1'bz;
  wire flag = ((a === 1'bz) || (b === 1'bz) || a) === 1'bz;
  wire [1:0] data = {a, b};
  initial begin
    for (int i = 0; i < 4; i++) begin
      {drive_a, drive_b} = 2'(i);
      #1;
      if (flag || ((data | {b,a}) === 2'bzz)) $fatal(1, "OR produced Z");
      if (((a && b) === 1'bz) || ((data & {b,a}) === 2'bzz)) $fatal(1, "AND produced Z");
      if ((a === 1'bz) != !drive_a) $fatal(1, "unmodified net");
    end
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
