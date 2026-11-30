// DESCRIPTION: Verilator: Verilog Test module
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

module source(input bit level, output wire value);
  assign value = level;
  wire [1:0] local_bus;
  tri1 parked;
  assign local_bus[0] = level;
  wire [1:0] moving;
  assign moving[level] = !level;
  wire [1:0] indirect;
  assign indirect[level] = level;
  wire [1:0] copied = indirect;
  wire [1:0] reversed_bits = {copied[0], copied[1]};
  wire [1:0] selected = level ? reversed_bits : copied;
endmodule

module open_drain(inout wire pin, input bit drive);
  assign pin = drive ? 1'b0 : 1'bz;
endmodule

module alias_source(input bit select_bit, value);
  wire [3:0] bus, mirror;
  alias bus = mirror;
  assign bus[{1'b0, select_bit}] = value;
  assign mirror[{1'b1, select_bit}] = !value;
endmodule

module alias_target;
  wire [3:0] bus, mirror;
  alias bus = mirror;
  assign bus[0] = 1'b1;
  assign mirror[2:1] = 2'b10;
  assign bus[3] = 1'b0;
endmodule

module t;
  bit select_bit, value;
  alias_source src(select_bit, value);
  alias_target dst();
  alias_target sibling();

  bit level, drive;
  wire sense = level;
  wire from_child;
  source child(level, from_child);
  tri0 down;
  open_drain other(down, drive);
  tri1 bus;
  open_drain device(bus, drive);
  wire floating;
  wire gated = drive ? level : 1'bz;
  wire [3:0] part;
  assign part[2:1] = {level, !level};
  wire [1:0] pulled;
  pullup(pulled[1]);
  assign pulled[0] = drive ? level : 1'bz;

  task automatic check_forced_pulls;
    if ({bus, down} !== 2'bzz) $fatal(1, "task reads forced pulls");
  endtask

  task automatic check_alias_force;
    #1;
    if (dst.bus !== 4'b0101) $fatal(1, "initial target %b", dst.bus);
    // Only the force expression reads src.mirror. Its undriven bit must stay Z.
    force dst.bus[2:1] = src.mirror[3:2];
    #1;
    if (dst.mirror !== 4'b0z11) $fatal(1, "forced alias slice %b", dst.mirror);
    if (sibling.mirror !== 4'b0101) $fatal(1, "force changed sibling %b", sibling.mirror);
    select_bit = 1;
    #1;
    if (dst.mirror !== 4'b01z1) $fatal(1, "updated alias slice %b", dst.mirror);
    release dst.mirror[2];
    select_bit = 0;
    value = 1;
    #1;
    if (dst.bus !== 4'b0101) $fatal(1, "partial alias release %b", dst.bus);
    select_bit = 1;
    #1;
    if (dst.mirror !== 4'b01z1) $fatal(1, "remaining forced bit %b", dst.mirror);
    release dst.bus[1];
    #1;
    if (dst.bus !== 4'b0101 || sibling.mirror !== 4'b0101) $fatal(1, "alias release");
  endtask

  initial begin
    #1;
    if (child.moving !== 2'bz1) $fatal(1, "hierarchical moving low bit");
    if (child.copied !== 2'bz0 || child.reversed_bits !== 2'b0z
        || child.selected !== 2'bz0) $fatal(1, "forwarded moving driver, level 0");
    if (sense !== 1'b0 || sense === 1'bz || !(1'bz !== sense)) $fatal(1, "driven zero");
    if (from_child === 'z || floating !== 'z || gated !== 'z) $fatal(1, "idle");
    if (part !== 4'bz01z || part[3] !== 'z || part[1] === 'z) $fatal(1, "partial");
    if (pulled !== 2'b1z || pulled[1] === 'z) $fatal(1, "pullup");
    if (bus !== 1'b1 || bus === 1'bz) $fatal(1, "idle pull");
    if (down !== 1'b0 || down === 1'bz) $fatal(1, "idle pulldown");
    force other.pin = 1'bz;
    force device.pin = 1'bz;
    #1;
    if (bus !== 1'bz) $fatal(1, "forced Z overrides pull");
    if (down !== 1'bz) $fatal(1, "forced Z overrides pulldown");
    check_forced_pulls();
    release other.pin;
    release device.pin;
    #1;
    if (bus !== 1'b1 || bus === 1'bz) $fatal(1, "released pull");
    if (down !== 1'b0 || down === 1'bz) $fatal(1, "released pulldown");
    drive = 1;
    #1;
    if (gated !== 1'b0 || gated === 'z) $fatal(1, "drive zero");
    level = 1;
    #1;
    if (child.moving !== 2'b0z) $fatal(1, "hierarchical moving high bit");
    if (child.copied !== 2'b1z || child.reversed_bits !== 2'bz1
        || child.selected !== 2'bz1) $fatal(1, "forwarded moving driver, level 1");
    if (sense !== 1'b1 || sense === 'z || from_child === 'z) $fatal(1, "driven one");
    if (gated !== 1'b1 || gated === 'z || part !== 4'bz10z) $fatal(1, "drive one");
    drive = 0;
    #1;
    if (gated !== 'z || sense === 'z) $fatal(1, "release");
    force part[2:1] = 'z;
    force child.local_bus = 2'b1z;
    force child.parked = 1'bz;
    #1;
    if (part !== 4'bzzzz || child.local_bus !== 2'b1z) $fatal(1, "force standalone nets");
    if (child.parked !== 1'bz) $fatal(1, "force pulled net");
    release child.parked;
    release child.local_bus;
    release part[2:1];
    #1;
    if (child.parked !== 1'b1 || child.parked === 1'bz) $fatal(1, "restore pulled net");
    if (part !== 4'bz10z || child.local_bus !== 2'bz1) $fatal(1, "restore standalone nets");
    check_alias_force();
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
