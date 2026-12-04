// DESCRIPTION: Verilator: Signed subscripts of unpacked arrays with nonzero bounds
//
// This file ONLY is placed under the Creative Commons Public Domain
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

module t;
  bit signed [2:0] k;
  bit [2:0] u;
  int ascending[-8:7], descending[7:-8];

  initial begin
    foreach (ascending[i]) ascending[i] = 100 + i;
    foreach (descending[i]) descending[i] = 200 + i;
    for (int i = -4; i <= 3; ++i) begin
      k = 3'(i);
      if (ascending[k] != 100 + i || descending[k] != 200 + i) $stop;
      descending[k] = 300 + i;
      if (descending[i] != 300 + i) $stop;
    end
    u = 7;
    if (ascending[u] != 107 || descending[u] != 207) $stop;
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
