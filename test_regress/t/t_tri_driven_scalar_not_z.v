// DESCRIPTION: Verilator: Verilog Test module
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

module source(input bit level, output wire value);
  assign value = level;
endmodule

module open_drain(inout wire pin, input bit drive);
  assign pin = drive ? 1'b0 : 1'bz;
endmodule

module t;
  bit level, drive;
  wire sense = level;
  wire from_child;
  source child(level, from_child);
  tri1 bus;
  open_drain device(bus, drive);
  wire floating;
  wire gated = drive ? level : 1'bz;
  wire [3:0] part;
  assign part[2:1] = {level, !level};
  wire [1:0] pulled;
  pullup(pulled[1]);
  assign pulled[0] = drive ? level : 1'bz;

  initial begin
    #1;
    if (sense !== 1'b0 || sense === 1'bz || !(1'bz !== sense)) $fatal(1, "driven zero");
    if (from_child === 'z || floating !== 'z || gated !== 'z) $fatal(1, "idle");
    if (part !== 4'bz01z || part[3] !== 'z || part[1] === 'z) $fatal(1, "partial");
    if (pulled !== 2'b1z || pulled[1] === 'z) $fatal(1, "pullup");
    if (bus !== 1'b1 || bus === 1'bz) $fatal(1, "idle pull");
    force device.pin = 1'bz;
    #1;
    if (bus !== 1'bz) $fatal(1, "forced Z overrides pull");
    release device.pin;
    #1;
    if (bus !== 1'b1 || bus === 1'bz) $fatal(1, "released pull");
    drive = 1;
    #1;
    if (gated !== 1'b0 || gated === 'z) $fatal(1, "drive zero");
    level = 1;
    #1;
    if (sense !== 1'b1 || sense === 'z || from_child === 'z) $fatal(1, "driven one");
    if (gated !== 1'b1 || gated === 'z || part !== 4'bz10z) $fatal(1, "drive one");
    drive = 0;
    #1;
    if (gated !== 'z || sense === 'z) $fatal(1, "release");
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
