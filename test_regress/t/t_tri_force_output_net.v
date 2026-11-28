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
module vector_device(output wire [3:0] data, input bit active, input logic [3:0] drive);
  assign data = 4'b1010;
  always @(posedge active) force data = drive;
  always @(negedge active) release data;
endmodule

module t;
  tri bus;
  bit active, value, host, hostval, float_bus;
  wire is_z, other_z;
  tri other;
  assign bus = host ? hostval : 1'bz;
  relay u(bus, active, value, float_bus, is_z);
  relay idle(other, 1'b0, 1'b0, 1'b0, other_z);
  logic third_bus;
  wire third_z;
  bit third_active, third_value, third_float;
  relay third(third_bus, third_active, third_value, third_float, third_z);
  wire [3:0] collapsed;
  logic [5:0] selected;
  bit [3:0] converted;
  bit vector_active, vector_done;
  logic [3:0] drive;
  vector_device net_port(collapsed, vector_active, drive);
  vector_device selected_port(selected[4:1], vector_active, drive);
  vector_device bit_port(converted, vector_active, drive);
  vector_device open_port(.data(), .active(vector_active), .drive(drive));

  initial begin
    #1;
    if (collapsed !== 4'ha || selected[4:1] !== 4'ha || converted !== 4'ha)
      $fatal(1, "initial vector drive");
    drive = 4'b1z01;
    vector_active = 1;
    #1;
    if (collapsed !== 4'b1z01 || selected[4:1] !== 4'b1z01
        || converted !== 4'b1001 || open_port.data !== 4'b1z01)
      $fatal(1, "forced bits across output connections");
    drive = 4'bz1z0;
    #1;
    if (collapsed !== 4'bz1z0 || selected[4:1] !== 4'bz1z0
        || converted !== 4'b0100 || open_port.data !== 4'bz1z0)
      $fatal(1, "forced bits after the RHS changed");
    vector_active = 0;
    #1;
    if (collapsed !== 4'ha || selected[4:1] !== 4'ha
        || converted !== 4'ha || open_port.data !== 4'ha)
      $fatal(1, "vector release");
    vector_done = 1;
  end

  initial begin
    #1;
    if (!third_z || third_bus !== 1'bz) $fatal(1, "inactive sibling output should float");
    if (bus !== 1'bz || !is_z || !other_z) $fatal(1, "initial float");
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
    third_value = 1;
    third_active = 1;
    #1; if (third_z || third_bus !== 1 || bus !== 1'bz) $fatal(1, "directional output drive");
    force third_bus = 0;
    #1; if (third.u.bus !== 1 || third_bus !== 0 || third_z) $fatal(1, "parent force crossed variable");
    release third_bus;
    third_value = 0;
    #1; if (third_z || third_bus !== 0) $fatal(1, "directional value update");
    third_float = 1;
    #1; if (!third_z || third_bus !== 1'bz) $fatal(1, "directional high impedance");
    third_active = 0;
    #1; if (!third_z || third_bus !== 1'bz) $fatal(1, "release on variable connection");
    if (!vector_done) $fatal(1, "vector checks incomplete");
    $write("*-* All Finished *-*\n");
    $finish;
  end
endmodule
