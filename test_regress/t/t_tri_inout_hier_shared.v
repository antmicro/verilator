// DESCRIPTION: Verilator: Verilog Test module
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

module target(output wire [1:0] sensed);
  if (1) begin : pad_io
    wire [1:0] bus;
    pullup (bus[1]);
    pulldown (bus[0]);
    assign sensed = bus;
  end
endmodule

module host(output wire [1:0] sensed);
  if (1) begin : g
    target pad(sensed);
  end
endmodule

module device(inout wire [1:0] bus, input bit [1:0] mask, data, output wire [1:0] sensed);
  for (genvar i = 0; i < 2; ++i) assign bus[i] = mask[i] ? data[i] : 1'bz;
  assign sensed = bus;
endmodule

module t;
  bit [1:0] m0, m1, m2;
  wire [1:0] a, b, c, observed0, observed1, observed2;
  host left(a), right(b), unused(c);
  device d0(left.g.pad.pad_io.bus, m0, 2'b00, observed0);
  device d1(left.g.pad.pad_io.bus, m1, 2'b11, observed1);
  device d2(right.g.pad.pad_io.bus, m2, 2'b11, observed2);

  task automatic check(input bit [1:0] l, r);
    if (a !== l || b !== r || c !== 2'b10
        || observed0 !== l || observed1 !== l || observed2 !== r)
      $fatal(1, "left=%b right=%b unused=%b devices=%b,%b,%b", a, b, c, observed0, observed1, observed2);
  endtask
  initial begin
    #1; check(2'b10, 2'b10);
    m0 = 2'b10;
    m1 = 2'b01;
    #1; check(2'b01, 2'b10);
    m2 = 2'b01;
    #1; check(2'b01, 2'b11);
    force d0.bus = 2'b10;
    #1; check(2'b10, 2'b11);
    release d0.bus;
    #1; check(2'b01, 2'b11);
    m0 = 0;
    m1 = 0;
    m2 = 0;
    #1; check(2'b10, 2'b10);
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
