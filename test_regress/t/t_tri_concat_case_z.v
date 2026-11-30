// DESCRIPTION: Verilator: Verilog Test module
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

module sensor(input wire [1:0] p, input bit value, output wire idle, active);
   assign idle = {p[0], value, p[1]} === 3'bz0z;
   assign active = {p[1], 1'bz, p[0], value} === 4'b1z01;
endmodule

module t;
   bit en, value;
   logic local_bit;
   wire driven = value;
   wire floating;
   wire [3:0] bus;
   assign bus[2:1] = en ? {value, !value} : 2'bzz;

   wire driven_alias, floating_alias;
   alias driven = driven_alias;
   alias floating = floating_alias;

   wire idle, active;
   sensor mon(bus[2:1], value, idle, active);

   initial begin
      local_bit = 0;
      #1;
      if ({driven, {floating, local_bit}, bus[2:1]} !== 5'b0z0zz) $stop;
      if ({bus[1], {local_bit, floating}, driven} === 4'bzzzz) $stop;
      if ({floating, 1'bz, driven} !== 3'bzz0) $stop;
      if ({driven_alias, floating_alias} !== 2'b0z) $stop;
      if (!idle || active) $stop;
      en = 1;
      value = 1;
      local_bit = 1;
      #1;
      if ({driven, {floating, local_bit}, bus[2:1]} !== 5'b1z110) $stop;
      if ({bus[1], {local_bit, floating}, driven} !== 4'b01z1) $stop;
      if ({driven, floating, 1'bz} !== 3'b1zz) $stop;
      if ({floating_alias, driven_alias} !== 2'bz1) $stop;
      if (idle || !active) $stop;
      en = 0;
      #1;
      if ({driven, {floating, local_bit}, bus[2:1]} !== 5'b1z1zz) $stop;
      $display("*-* All Finished *-*");
      $finish;
   end
endmodule
