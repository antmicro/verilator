// DESCRIPTION: Verilator: Verilog Test module
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

module t;
  byte unsigned data[];
  byte unsigned got[];
  byte unsigned fixed4[4];
  int base;
  bit equal_slices;
  byte signed small_base;
  int unsigned large_base;
  longint unsigned wide_base;
  bit clk;
  byte unsigned stored[];
  byte unsigned fixed_rhs[2] = '{10, 11};
  int nba_base;
  always @(posedge clk) begin
    stored[nba_base +: 2] <= fixed_rhs;
    nba_base = 3;
  end
  task automatic change(output byte unsigned arg[2]);
    arg = '{21, 22};
  endtask
  initial begin
    data = '{1, 2, 3, 4, 5, 6, 7};
    base = 1;
    got = data[base++ +: 4];
    if (got.size() != 4 || got[0] != 2 || got[3] != 5 || base != 2) $stop;
    fixed4 = data[base + 3 -: 4];
    if (fixed4[0] != 3 || fixed4[3] != 6) $stop;
    data[base +: 4] = data[base-1 +: 4];
    if (data[2] != 2 || data[4] != 4 || data[5] != 5 || data[6] != 7) $stop;
    base = -2;
    got = data[base +: 4];
    if (got.size() != 4 || got[0] != 0 || got[1] != 0 || got[2] != 1 || got[3] != 2) $stop;
    got = '{11, 12, 13, 14};
    data[base++ +: 4] = got;
    if (base != -1 || data[0] != 13 || data[1] != 14 || data[2] != 2 || data.size() != 7) $stop;
    base = 7;
    data[base -: 2] = '{31, 32};
    if (data[6] != 31 || data.size() != 7) $stop;
    small_base = -1;
    got = data[small_base +: 3];
    if (got[0] != 0 || got[1] != 13 || got[2] != 14 || $bits(data[small_base +: 3]) != 24) $stop;
    large_base = '1;
    got = data[large_base +: 2];
    if (got[0] != 0 || got[1] != 0) $stop;
    wide_base = '1;
    got = data[wide_base +: 2];
    if (got[0] != 0 || got[1] != 0) $stop;
    wide_base = 0;
    got = data[wide_base -: 2];
    if (got[0] != 0 || got[1] != 13) $stop;
    base = 1;
    equal_slices = data[base++ +: 2] == data[1 +: 2];
    if (!equal_slices || base != 2) $stop;
    change(data[base +: 2]);
    if (data[base] != 21 || data[base + 1] != 22) $stop;
    stored = new[5];
    nba_base = 1;
    #1; clk = 1;
    #1;
    if (stored[1] != 10 || stored[2] != 11 || stored[3] != 0 || stored[4] != 0) $stop;
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
