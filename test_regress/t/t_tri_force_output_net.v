// DESCRIPTION: Verilator: Verilog Test module
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

module device(output wire bus, input bit active, value, float_bus, output wire is_z);
`ifdef EXPLICIT_FLOAT
  assign bus = 1'bz;
`endif
  assign is_z = bus === 1'bz;
  always @(posedge active) force bus = float_bus ? 1'bz : value;
  always @(negedge active) release bus;
endmodule
`ifdef EXPLICIT
module link(inout wire bus
`else
module link(inout bus
`endif
, input bit active, value, float_bus, output wire is_z);
  device u(bus, active, value, float_bus, is_z);
endmodule
module relay(output wire bus, input bit active, value, float_bus, output wire is_z);
  link u(bus, active, value, float_bus, is_z);
endmodule
module t;
  tri bus;
  bit active, value, host, hostval, float_bus;
  wire is_z, other_z;
  tri other;
  assign bus = host ? hostval : 1'bz;
  relay u(bus, active, value, float_bus, is_z);
  relay idle(other, 1'b0, 1'b0, 1'b0, other_z);
  initial begin
    #1; if (bus !== 1'bz || !is_z || !other_z) $fatal(1, "initial float");
    value = 1;
    active = 1;
    #1; if (is_z || bus === 1'bz || bus !== 1) $fatal(1, "force on floating bus");
    host = 1;
    #1; if (bus !== 1 || !other_z) $fatal(1, "force must override host only on this bus");
    value = 0;
    #1; if (bus !== 0) $fatal(1, "force must track expression");
    float_bus = 1;
    #1; if (bus !== 1'bz || !is_z) $fatal(1, "forced Z must override host");
    value = 1;
    active = 0;
    #1; if (bus !== 0 || is_z) $fatal(1, "release must expose host");
    host = 0;
    #1; if (bus !== 1'bz) $fatal(1, "release to high impedance");
    $write("*-* All Finished *-*\n");
    $finish;
  end
endmodule
