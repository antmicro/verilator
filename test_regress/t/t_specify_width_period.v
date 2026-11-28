// DESCRIPTION: Verilator: Verilog Test module
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 Antmicro
// SPDX-License-Identifier: CC0-1.0

`timescale 1ns/1ps
module timing_cell(input wire p, w, g, input wire [1:0] enable);
  bit period_notifier, width_notifier, low_notifier, gated_notifier;
  specify
    specparam base = 2.0, limit = base + 1.0, threshold = 1.25;
    $period(posedge p &&& enable, 5, period_notifier);
    $width(posedge w, limit, threshold, width_notifier);
    $width(negedge w, 1, 0, low_notifier);
    $width(posedge g &&& enable, 10, 0, gated_notifier);
  endspecify
endmodule

module t;
  specparam narrow = 3'b101, wide = 95'h4000_0000_0000_0000_0000_0001;
  specparam [2:0] ranged = 3'd7;
  specparam fraction = 1.25;
  bit p, w, g;
  bit [1:0] enable;
  timing_cell u(p, w, g, enable);
  initial begin
    if ($bits(narrow) != 3 || $bits(wide) != 95 || $bits(ranged) != 3) $stop;
    if (ranged != 7 || fraction != 1.25) $stop;
    enable = 1;
    #1 p = 1;
    #1 p = 0;
    #3 p = 1;  // 4 ns period
    #1 p = 0;
    if (!u.period_notifier) $stop;
    #4 p = 1;  // 5 ns is legal
    #1 p = 0;
    if (!u.period_notifier) $stop;
    enable = 2;  // Only bit zero qualifies the event
    #1 p = 1;
    #1 p = 0;
    if (!u.period_notifier) $stop;
    w = 1;
    #1.25 w = 0;  // At the glitch threshold
    #1;
    if (u.width_notifier || u.low_notifier) $stop;
    w = 1;
    #1.5 w = 0;  // Between the threshold and limit
    #0.5 w = 1;  // Short low pulse
    #1;
    if (!u.width_notifier || !u.low_notifier) $stop;
    #2 w = 0;  // Exactly 3 ns
    #1;
    if (!u.width_notifier || !u.low_notifier) $stop;
    enable = 1;
    #1 g = 1;
    #1 enable = 0;
    #1 g = 0;  // End the qualified pulse after enable drops
    #1;
    if (!u.gated_notifier) $stop;
    g = 1;  // This pulse has no qualified reference edge
    #1 enable = 1;
    #1 g = 0;
    #1;
    if (!u.gated_notifier) $stop;
    $write("*-* All Finished *-*\n");
    $finish;
  end
endmodule

`ifdef TEST_BAD
module invalid_checks(input wire clk);
  specparam invalid_limit = -1;
`ifdef TEST_BAD_PARAM
  localparam real invalid_parameter = invalid_limit;
`endif
  specify
    $width(posedge clk, invalid_limit);
  endspecify
endmodule
`endif

`ifdef TEST_UNSUPPORTED
module unsupported_checks(input wire [1:0] data, input wire clk, enable);
  specify
    $period(posedge data, 2);
    $width(edge [01, 10] clk, 3);
    $period(edge [01] clk &&& enable, 4);
    $period(posedge data[0], 2);
  endspecify
endmodule
`endif

`ifdef TEST_BAD_RANGE
module invalid_ranges;
  specparam [3:0] width = 4;
  logic [width-1:0] packed_value;
  logic unpacked_value[width];
endmodule
`endif
