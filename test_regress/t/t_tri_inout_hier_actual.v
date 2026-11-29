// DESCRIPTION: Verilator: Verilog Test module
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

module device(input bit drive, inout wire pin, output wire observed);
  assign pin = drive ? 1'b0 : 1'bz;
  assign observed = pin;
endmodule

module wrapper(
`ifdef PORT
  inout wire bus,
`endif
  output wire observed);
`ifndef PORT
  wire bus;
`endif
  pullup(bus);
  assign observed = bus;
endmodule

module t;
  bit drive;
  wire slave_value, host_value;
`ifdef PORT
  wire bus;
  wrapper host(.bus(bus), .observed(host_value));
  device slave(.drive(drive), .pin(bus), .observed(slave_value));
`else
  wrapper host(.observed(host_value));
  device slave(.drive(drive), .pin(host.bus), .observed(slave_value));
`endif
  initial begin
    #1;
    if ({host_value, slave_value} !== 2'b11) $fatal(1, "idle pull-up");
    drive = 1;
    #1;
    if ({host_value, slave_value} !== 2'b00) $fatal(1, "device drive");
    drive = 0;
    #1;
    if ({host_value, slave_value} !== 2'b11) $fatal(1, "release");
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
