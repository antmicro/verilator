// DESCRIPTION: Verilator: Verilog Test module
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 Antmicro
// SPDX-License-Identifier: CC0-1.0

module t;
  wire [15:0] words[3:2][5:6];
  logic [15:0] live[-2:-1][7:6];
  logic [15:0] store[3:2][5:6];
  for (genvar i = 2; i <= 3; ++i) begin
    for (genvar j = 5; j <= 6; ++j) begin
      assign words[i][j] = 16'(10 * i + j);
    end
  end
  typedef logic [15:0] mem_t[3:2][5:6];
  logic [63:0] packed_bits;
  initial begin
    live = '{'{16'h1234, 16'h5678}, '{16'h9abc, 16'hdef0}};
    force words = live;
    force store = live;
    #1;
    if (words[3][5] !== 16'h1234 || words[3][6] !== 16'h5678
        || words[2][5] !== 16'h9abc || words[2][6] !== 16'hdef0) $stop;
    if (store !== words) $stop;
    release words[3];
    live[-2][6] = 16'h2222;
    live[-1][7] = 16'h3333;
    #1;
    if (words[3][5] !== 35 || words[3][6] !== 36
        || words[2][5] !== 16'h3333 || words[2][6] !== 16'hdef0) $stop;
    if (store[3][6] !== 16'h2222 || store[2][5] !== 16'h3333) $stop;
    force words = '{'{16'h4173, 16'h2146}, '{16'ha0b1, 16'hfc83}};
    #1;
    if (words[3][6] !== 16'h2146 || words[2][5] !== 16'ha0b1) $stop;
    packed_bits = 64'h3141_5926_5358_9793;
    force words = mem_t'(packed_bits);
    #1;
    if (words[3][6] !== 16'h5926 || words[2][5] !== 16'h5358) $stop;
    release words;
    release store;
    live[-1][7] = 16'h8888;
    #1;
    if (words[2][5] !== 25 || words[2][6] !== 26) $stop;
    if (store[2][5] !== 16'h3333) $stop;
    store[2][5] = 16'h4444;
    #1;
    if (store[2][5] !== 16'h4444) $stop;
    $write("*-* All Finished *-*\n");
    $finish;
  end
endmodule
