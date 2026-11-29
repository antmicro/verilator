// DESCRIPTION: Verilator: Verilog Test module
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

module pad;
  wire [1:0] bus;
  pulldown(bus[1]);
endmodule

module wrapper;
  pad io();
endmodule

module device(inout wire [1:0] pin, input bit active);
  assign pin = active ? 2'b10 : 2'bzz;
endmodule

module observer(output wire [1:0] observed);
  tri1 [1:0] sample_bus;
  assign sample_bus = t.right.io.bus;
  assign observed = sample_bus;
endmodule

module t;
  bit left_active, right_active;
  wrapper left(), right();
  device a(left.io.bus, left_active);
  device b(right.io.bus, right_active);

  tri1 [1:0] left_read;
  assign left_read = left.io.bus;
  wire [1:0] right_read;
  observer probe(right_read);

  task automatic check(input bit [1:0] l, r);
    if (left_read !== l || right_read !== r)
      $fatal(1, "left=%b right=%b expected=%b,%b", left_read, right_read, l, r);
  endtask
  initial begin
    #1; check(2'b01, 2'b01);
    left_active = 1;
    #1; check(2'b10, 2'b01);
    right_active = 1;
    #1; check(2'b10, 2'b10);
    left_active = 0;
    #1; check(2'b01, 2'b10);
    right_active = 0;
    #1; check(2'b01, 2'b01);
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
