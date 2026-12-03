// DESCRIPTION: Verilator: Verilog Test module
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

// verilog_format: off
`define stop $stop
`define checkd(gotv,expv) do if ((gotv) !== (expv)) begin $write("%%Error: %s:%0d:  got=%0d exp=%0d\n", `__FILE__,`__LINE__, (gotv), (expv)); `stop; end while(0);
// verilog_format: on

module t;
  initial begin
    byte unsigned q[$];
    byte unsigned tail[2];
    byte unsigned joined[$];

    q = '{151{8'd0, 8'd1, 8'd2, 8'd3, 8'd4, 8'd5, 8'd6, 8'd7, 8'd8, 8'd9}};
    `checkd(q.size(), 1510);
    foreach (q[i]) `checkd(q[i], 8'(i % 10));

    tail = '{8'd42, 8'd91};
    joined = {8'd71, q, tail, 8'd13};
    `checkd(joined.size(), 1514);
    `checkd(joined[0], 8'd71);
    foreach (q[i]) `checkd(joined[i + 1], q[i]);
    `checkd(joined[1511], tail[0]);
    `checkd(joined[1512], tail[1]);
    `checkd(joined[1513], 8'd13);
    $write("*-* All Finished *-*\n");
    $finish;
  end
endmodule
