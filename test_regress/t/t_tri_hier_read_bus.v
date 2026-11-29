// DESCRIPTION: Verilator: Verilog Test module
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

module reader(output wire [2:0] o0, o1);
  tri0 [2:0] r0;
  tri1 [2:0] r1;
  assign r0 = t.dut.bus;
  assign r1 = t.dut.bus;
  assign o0=r0, o1=r1;
endmodule
module leaf(input bit active);
  wire floating;
  wire driven = active;
  wire [2:0] bus;
  pullup(bus[2]);
  pulldown(bus[1]);
  assign bus[0] = active ? 1'b1 : 1'bz;
endmodule
module t;
  bit active;
  leaf dut(active);
  wire [2:0] u0,u1;
  reader probe(u0,u1);
  tri0 [2:0] d0;
  tri1 [2:0] d1;
  assign d0 = dut.bus, d1 = dut.bus;
  tri0 floating0;
  tri1 floating1, driven;
  assign floating0 = dut.floating;
  assign floating1 = dut.floating;
  assign driven = dut.driven;
  initial begin
    #1;
    if ({floating0, floating1, driven} !== 3'b010) $fatal(1, "plain nets");
    if ({d0,d1,u0,u1} !== {3'b100,3'b101,3'b100,3'b101}) $fatal(1, "idle");
    active = 1;
    #1;
    if (driven !== 1'b1) $fatal(1, "plain net driven");
    if ({d0,d1,u0,u1} !== {3'b101,3'b101,3'b101,3'b101}) $fatal(1, "drive");
    active = 0;
    #1;
    if ({d0,d1,u0,u1} !== {3'b100,3'b101,3'b100,3'b101}) $fatal(1, "release");
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
