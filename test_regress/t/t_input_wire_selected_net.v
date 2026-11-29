// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0
module leaf(input wire rail, input bit enable, output wire sampled);
  assign rail = enable ? 1'b1 : 1'bz;
  assign sampled = rail;
endmodule
module mid #(parameter int BIT_NUM = 1)(input wire [1:0] netbus, input bit enable, output wire sampled);
  function automatic int pick(int i);
    return i % 2;
  endfunction
  leaf child(netbus[pick(BIT_NUM)], enable, sampled);
endmodule
module sample_only(input wire value, output wire sampled);
  assign sampled = value;
endmodule
module t;
  bit indices[$];
  wire queue_sampled, indexed_sampled;
  sample_only qlast(indices[$], queue_sampled);
  tri [2:0] pins;
  sample_only netbit(pins[{1'b0, indices[$]}], indexed_sampled);
  bit enable, external_drive;
  wire sampled;
  assign pins[2] = external_drive ? 1'b0 : 1'bz;
  assign pins[1:0] = 2'b01;
  localparam int BASE = 1;
  mid m(pins[BASE + 1:BASE], enable, sampled);
  tri [1:0] other_pins;
  wire other_sampled;
  mid #(.BIT_NUM(0)) other(other_pins, enable, other_sampled);
  initial begin
    indices = '{1'b1, 1'b0};
    external_drive = 1;
    #1;
    if (pins !== 3'b001 || sampled !== 0) $fatal(1, "external drive");
    if (queue_sampled !== 0 || indexed_sampled !== 1) $fatal(1, "queue index zero");
    indices.push_back(1);
    external_drive = 0;
    enable = 1;
    #1;
    if (pins !== 3'b101 || sampled !== 1) $fatal(1, "outward drive");
    if (queue_sampled !== 1 || indexed_sampled !== 0) $fatal(1, "queue index one");
    if (other_pins !== 2'bz1 || other_sampled !== 1) $fatal(1, "overridden bit select");
    enable = 0;
    #1;
    if (pins !== 3'bz01) $fatal(1, "release");
    if (other_pins !== 2'bzz) $fatal(1, "overridden bit release");
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
