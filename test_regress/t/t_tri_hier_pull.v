// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0
module block(input bit drive);
  tri [2:0] pins;
  tri line;
  assign pins = drive ? 3'b010 : 3'bzzz;
  assign line = drive ? 1'b0 : 1'bz;
endmodule
module t;
  bit drive;
  block left(drive), right(drive);
  pullup(left.line);
  pullup(left.pins[0]);
  pulldown(left.pins[1]);
  pullup(right.pins[1]);
  initial begin
    #1;
    if (left.line !== 1 || right.line !== 1'bz ||
        left.pins[2] !== 1'bz || left.pins[1:0] !== 2'b01 ||
        right.pins[2] !== 1'bz || right.pins[1] !== 1'b1 || right.pins[0] !== 1'bz) $fatal(1, "per-instance pulls");
    drive=1;
    #1;
    if (left.line !== 0 || left.pins !== 3'b010 || right.pins !== 3'b010) $fatal(1, "active drive");
    drive=0;
    #1;
    if (left.line !== 1 || left.pins[2] !== 1'bz || left.pins[1:0] !== 2'b01 ||
        right.pins[2] !== 1'bz || right.pins[1] !== 1'b1 || right.pins[0] !== 1'bz) $fatal(1, "release");
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
