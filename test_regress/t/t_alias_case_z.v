// DESCRIPTION: Verilator: Verilog Test module
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

module indexed_alias(input bit level);
  wire [1:0] bus, mirror;
  alias bus = mirror;
  assign bus[level] = !level;
  wire [1:0] sender, sender_view;
  alias sender = sender_view;
  assign sender[level] = !level;
  wire [1:0] plain_sender;
  assign plain_sender[level] = !level;
  wire [1:0] shared, shared_view;
  alias shared = shared_view;
  assign shared[level] = level;
  wire [1:0] forwarded = shared_view;
endmodule

module t;
  bit level;
  indexed_alias lo(level), hi(!level);
  wire a = level, b, c;
  alias a = b = c;
  wire empty_a, empty_b;
  alias empty_a = empty_b;
  wire [3:0] lane_a, lane_b;
  alias lane_a = lane_b;
  assign lane_a[0] = level;
  assign lane_b[2] = !level;
  wire [1:0] indexed, view;
  alias indexed = view;
  assign indexed[level] = !level;
  wire [1:0] scratch;
  assign scratch[level] = level;
  wire [1:0] force_value = scratch;

  initial begin
    #1;
    if (a === 'z || b === 'z || c === 'z || c !== 1'b0) $fatal(1, "driven alias");
    if (empty_a !== 'z || empty_b !== 'z) $fatal(1, "undriven alias");
    if (lane_a !== 4'bz1z0 || lane_b !== 4'bz1z0) $fatal(1, "partitioned drivers");
    if (view !== 2'bz1 || view === 2'bz0) $fatal(1, "indexed low bit");
    if (lo.mirror !== 2'bz1 || hi.mirror !== 2'b0z) $fatal(1, "instance masks");
    level = 1;
    #1;
    if (b === 'z || c !== 1'b1) $fatal(1, "driven one");
    if (lane_a !== 4'bz0z1 || lane_b !== 4'bz0z1) $fatal(1, "partitioned one");
    if (view !== 2'b0z || view === 2'b1z) $fatal(1, "indexed high bit");
    if ({lo.bus[0], hi.mirror[1]} !== 2'bzz) $fatal(1, "released instance bits");
    if (lo.mirror !== 2'b0z || hi.mirror !== 2'bz1) $fatal(1, "moving instance masks");
    force lo.bus[0] = 1'b1;
    force lo.mirror[1] = 1'bz;
    #1;
    if (lo.mirror !== 2'bz1 || hi.bus !== 2'bz1) $fatal(1, "force selected aliases");
    release lo.mirror[0];
    #1;
    if (lo.bus !== 2'bzz) $fatal(1, "release forced floating bit");
    release lo.bus[1];
    #1;
    if (lo.mirror !== 2'b0z || hi.mirror !== 2'bz1) $fatal(1, "restore instance drivers");
    // This source alias is observed only by the force RHS.
    force lo.bus = {hi.sender[1], hi.sender_view[0]};
    #1;
    if (lo.mirror !== 2'bz1) $fatal(1, "force reads source alias mask");
    level = 0;
    #1;
    if (lo.mirror !== 2'b0z) $fatal(1, "force follows source driver");
    release lo.mirror;
    #1;
    if (lo.bus !== 2'bz1) $fatal(1, "release restores target mask");
    force lo.bus = hi.plain_sender;
    #1;
    if (lo.mirror !== 2'b0z) $fatal(1, "force reads ordinary source mask");
    level = 1;
    #1;
    if (lo.bus !== 2'bz1) $fatal(1, "ordinary source driver moved");
    release lo.mirror;
    #1;
    if (lo.bus !== 2'b0z) $fatal(1, "restore after ordinary source force");
    if (lo.forwarded !== 2'b1z || hi.forwarded !== 2'bz0) $fatal(1, "forwarded aliases");
    force indexed = force_value;
    #1;
    if (view !== 2'b1z) $fatal(1, "local force reads copied source");
    level = 0;
    #1;
    if (view !== 2'bz0) $fatal(1, "local force follows moving driver");
    if (lo.forwarded !== 2'bz0 || hi.forwarded !== 2'b1z) $fatal(1, "moved alias drivers");
    release view;
    #1;
    if (indexed !== 2'bz1) $fatal(1, "restore after local source force");
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
