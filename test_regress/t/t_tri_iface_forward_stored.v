// DESCRIPTION: Verilator: Forward procedural interface data through a packed input.
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

interface channel;
  logic [66:0] data;
  task automatic send(input logic [66:0] value);
    data = value;
    if (data !== value) $fatal(1, "immediate local read");
  endtask
endinterface

module relay(input wire [67:0] data, output wire [67:0] forwarded);
  assign forwarded = data;
endmodule

module t;
  channel local_write();
  channel remote_write();
  tri1 [67:0] local_high, remote_high;
  tri0 [67:0] local_low, remote_low;
  wire [67:0] forwarded_local, forwarded_remote;
  relay local_sink({1'b1, local_write.data}, forwarded_local);
  relay remote_sink({1'b0, remote_write.data}, forwarded_remote);
  assign local_high = forwarded_local;
  assign local_low = forwarded_local;
  assign remote_high = forwarded_remote;
  assign remote_low = forwarded_remote;

  task automatic send(input logic [66:0] value);
    remote_write.data = value;
    if (remote_write.data !== value) $fatal(1, "immediate remote read");
  endtask

  task automatic check(input bit [66:0] value);
    local_write.send(value);
    send(~value);
    #1;
    if (local_high !== {1'b1, value} || local_low !== local_high) $stop;
    if (remote_low !== {1'b0, ~value} || remote_high !== remote_low) $stop;
  endtask


  bit drive;
  bit [66:0] data;
  channel releasable();
  wire [67:0] forwarded_dynamic;
  relay third_sink({1'b0, releasable.data}, forwarded_dynamic);
  tri1 [67:0] high;
  tri0 [67:0] low;
  assign high = forwarded_dynamic;
  assign low = forwarded_dynamic;
  always_comb releasable.data = drive ? data : 'z;

  channel untouched();
  wire [67:0] forwarded_unwritten;
  relay fourth_sink({1'b0, untouched.data}, forwarded_unwritten);
  tri1 [67:0] untouched_high;
  tri0 [67:0] untouched_low;
  assign untouched_high = forwarded_unwritten;
  assign untouched_low = forwarded_unwritten;

  initial begin
    check(67'h4_dead_beef_cafe_f00d);
    if (high !== {1'b0, {67{1'b1}}} || low !== '0) $fatal(1, "floating mask %h %h", high, low);
    drive = 1;
    data = 93;
    if (untouched.data === {67{1'bz}} || untouched_low !== untouched_high) $stop;
    check('0);
    if (high !== 93 || low !== 93) $fatal(1, "driven mask");
    check('1);
    $write("*-* All Finished *-*\n");
    $finish;
  end
endmodule
