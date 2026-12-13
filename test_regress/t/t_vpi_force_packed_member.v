// DESCRIPTION: Verilator: VPI member force uses the packed aggregate's controls
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 Antmicro
// SPDX-License-Identifier: CC0-1.0

typedef struct packed {
  logic valid;
  logic [1:0][255:0] data;
} packet_t;

typedef union packed {
  logic [512:0] raw;
  packet_t pkt;
} entry_t;

module receiver (
    input packet_t packet_i /*verilator public_flat_rw*/ /*verilator forceable*/,
    output packet_t packet_o
);
  assign packet_o = packet_i;
endmodule

module t;
  import "DPI-C" context function int force_value(input string path, input int value);
  import "DPI-C" context function int release_value(input string path);
  import "DPI-C" context function int read_value(input string path);

  packet_t src, seen;
  receiver u(src, seen);
  entry_t live;
  wire entry_t words[2] /*verilator public_flat_rw*/ /*verilator forceable*/;
  assign words[0] = src;
  assign words[1] = src;

  initial begin
    src = '1;
    live = '1;
    #1;
    if (read_value("t.u.packet_i.valid") != 1) $stop;
    if (force_value("t.u.packet_i.valid", 0) == 0) $stop;
    if (read_value("t.u.packet_i.valid") != 0) $stop;
    #1;
    if (seen.valid !== 0 || seen.data !== '1) $stop;
    src.data = '0;
    #1;
    if (seen !== '0) $stop;
    if (release_value("t.u.packet_i.valid") == 0) $stop;
    if (read_value("t.u.packet_i.valid") != 1) $stop;
    #1;
    if (seen !== src) $stop;

    force words[1] = live;
    #1;
    if (force_value("t.words[1].pkt.valid", 0) == 0) $stop;
    #1;
    if (words[1].pkt.valid !== 0 || words[1].pkt.data !== '1 || words[0] !== src) $stop;
    live.pkt.data[0] = '0;
    #1;
    if (words[1].pkt.data !== live.pkt.data || words[1].pkt.valid !== 0) $stop;
    if (release_value("t.words[1].pkt.valid") == 0) $stop;
    #1;
    if (words[1].pkt.valid !== 1 || words[1].pkt.data !== live.pkt.data) $stop;
    release words[1];
    #1;
    if (words[1] !== src || words[0] !== src) $stop;
    $write("*-* All Finished *-*\n");
    $finish;
  end
endmodule
