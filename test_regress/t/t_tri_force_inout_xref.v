// DESCRIPTION: Verilator: Verilog Test module
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 Antmicro
// SPDX-License-Identifier: CC0-1.0

module master(inout wire [3:0] port);
endmodule

module slave(inout wire [3:0] port, input bit host,
             output wire all_z, partial_a, partial_b);
  assign port = host ? 4'b0101 : 4'bzzzz;
  assign all_z = port === 4'bzzzz;
  assign partial_a = port === 4'b1zz0;
  assign partial_b = port === 4'bz01z;
endmodule

module t;
  tri [3:0] net /*verilator public_flat_rw*/;
  bit high, host;
  wire all_z, partial_a, partial_b;
  master left(net);
  slave right(net, host, all_z, partial_a, partial_b);
  initial begin
    #1;
    if (net !== 4'bzzzz || !all_z) $fatal(1, "initial Z");
    high = 1;
    force left.port = high ? 4'b1zz0 : 4'bz01z;
    if (right.port !== 4'b1zz0 || net !== 4'b1zz0) $fatal(1, "immediate force");
    #1;
    if (net !== 4'b1zz0 || !partial_a) $fatal(1, "forced mixed bus");
    host = 1;
    high = 0;
    #1;
    if (net !== 4'bz01z || !partial_b) $fatal(1, "forced mixed bus over host");
    release right.port;
    if (left.port !== 4'b0101 || net !== 4'b0101) $fatal(1, "immediate release");
    #1;
    if (net !== 4'b0101 || partial_b || all_z) $fatal(1, "sibling release");
    host = 0;
    #1;
    if (net !== 4'bzzzz || !all_z) $fatal(1, "host released");
    $write("*-* All Finished *-*\n");
    $finish;
  end
endmodule
