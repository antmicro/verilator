// DESCRIPTION: Selected hierarchical drivers retain independent bit enables
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

module pads(output wire [3:0] sense);
  tri1 [3:0] pins;
  assign sense = pins;
endmodule

module t;
  bit drive, tail_drive;
  bit [1:0] data;
  wire [3:0] left_value, right_value;
  pads left(left_value), right(right_value);
  assign left.pins[2:1] = drive ? data : 2'bzz;
  bufif1(left.pins[0], data[1], tail_drive);
  assign right.pins[3] = drive ? 1'b0 : 1'bz;

  task automatic check(input bit [3:0] l, r);
    if (left_value !== l || right_value !== r)
      $fatal(1, "got %b %b; expected %b %b", left_value, right_value, l, r);
  endtask
  initial begin
    #1; check(4'b1111, 4'b1111);
    drive = 1;
    #1; check(4'b1001, 4'b0111);
    tail_drive = 1;
    #1; check(4'b1000, 4'b0111);
    data = 2'b10;
    #1; check(4'b1101, 4'b0111);
    drive = 0;
    #1; check(4'b1111, 4'b1111);
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
