// DESCRIPTION: Verilator: Verilog Test module
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2022 Antmicro Ltd
// SPDX-License-Identifier: CC0-1.0

module t;
  wire (weak0, highz1) a = 1;
  wire (strong1, highz0) b = 0;
  wire (highz0, pull1) c = 0;
  wire (highz1, supply0) d = 1;

  reg [3:0] data;
  reg release_data;
  wire [3:0] src = release_data ? 4'bz : data;
  wire [3:0] high, low, high_floating, low_floating;
  genvar i;
  for (i = 0; i < 4; i = i + 1) begin : gen_pull
    pulldown (weak0) (high[i]);
    pullup (weak1) (low[i]);
  end
  assign (pull1, highz0) high = src;
  assign (pull0, highz1) low = src;
  assign (highz0, strong1) high_floating = src;
  assign (highz1, strong0) low_floating = src;

  initial begin
    data = 4'b0101;
    #1;
    if (a !== 1'bz || b !== 1'bz || c !== 1'bz || d !== 1'bz) $stop;
    if (high !== data || low !== data) $stop;
    if (high_floating !== 4'bz1z1 || low_floating !== 4'b0z0z) $stop;
    data = ~data;
    #1;
    if (high !== data || low !== data) $stop;
    if (high_floating !== 4'b1z1z || low_floating !== 4'bz0z0) $stop;
    release_data = 1;
    #1;
    if (high !== 0 || low !== 4'hf || high_floating !== 4'bz || low_floating !== 4'bz) $stop;
    $write("*-* All Finished *-*\n");
    $finish;
  end
endmodule
