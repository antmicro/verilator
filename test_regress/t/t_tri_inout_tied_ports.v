// DESCRIPTION: Verilator: Instance connections between tristate ports
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

module feedback(inout wire src, inout wire dst);
  assign dst = src;
endmodule

module t;
  bit source_enable, value, dest_enable;
  wire floating;
  wire src = source_enable ? value : 1'bz;
  wire dst = dest_enable ? 1'b1 : 1'bz;
  feedback tied(floating, floating);
  feedback distinct(src, dst);

  initial begin
    #1;
    if (floating !== 1'bz || src !== 1'bz || dst !== 1'bz) $stop;
    source_enable = 1;
    #1;
    if (dst !== 1'b0) $stop;
    value = 1;
    #1;
    if (dst !== 1'b1) $stop;
    source_enable = 0;
    #1;
    if (src !== 1'bz || dst !== 1'bz) $stop;
    dest_enable = 1;
    #1;
    if (src !== 1'bz || dst !== 1'b1) $stop;
    dest_enable = 0;
    #1;
    if (floating !== 1'bz || dst !== 1'bz) $stop;
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
