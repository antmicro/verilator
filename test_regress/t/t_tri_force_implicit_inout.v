// DESCRIPTION: Verilator: Verilog Test module
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

module driver(inout wire pin, input bit active, output wire floating);
  assign pin = 1'bz;
  assign floating = pin === 1'bz;
  always @(posedge active) force pin = 1;
  always @(negedge active) release pin;
endmodule

module bridge(
`ifdef EXPLICIT_NET
  inout wire pin,
`else
  inout pin,
`endif
  input bit active, output wire floating);
  driver src(pin, active, floating);
endmodule

module t;
  tri pin, sibling;
  wire floating, sibling_floating;
  bit active, host_drive;
  assign pin = host_drive ? 1'b0 : 1'bz;
  bridge used(pin, active, floating);
  bridge idle(sibling, 1'b0, sibling_floating);
  initial begin
    #1;
    if (pin !== 1'bz || !floating || !sibling_floating) $fatal(1, "idle pins");
    active = 1;
    #1;
    if (pin !== 1 || floating || !sibling_floating) $fatal(1, "force");
    host_drive = 1;
    #1;
    if (pin !== 1) $fatal(1, "force must override the host");
    active = 0;
    #1;
    if (pin !== 0 || floating || !sibling_floating) $fatal(1, "release");
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
