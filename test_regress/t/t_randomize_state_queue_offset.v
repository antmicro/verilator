// DESCRIPTION: Verilator: Wide indexed reads of state queues and dynamic arrays
//
// This file ONLY is placed under the Creative Commons Public Domain
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

class Lookup;
  bit [8:0] q[$], d[];
  rand bit signed [64:0] key;
  rand bit [8:0] value;

  function void run();
    q = '{71, 82};
    d = '{55, 66};
    if (randomize() with {key == 1; value == q[key];} != 1 || value != 82) $stop;
    if (randomize() with {key == 1; value == d[key];} != 1 || value != 66) $stop;
    if (randomize() with {key == 65'h1_0000_0000_0000_0001; value == q[key];} != 0) $stop;
    if (randomize() with {key == -1; value == d[key];} != 0) $stop;
    if (randomize() with {value == q[$-key]; value == 71;} != 1 || key != 1) $stop;
    if (randomize() with {key == -1; value == q[$-key];} != 0) $stop;
    if (randomize() with {key == 65'h1_0000_0000_0000_0000; value == q[$-key];} != 0) $stop;
    if (q != '{71, 82} || d != '{55, 66}) $stop;
    q.delete();
    if (randomize() with {key == 0; value == q[$-key];} != 0) $stop;
  endfunction
endclass

module t;
  initial begin
    automatic Lookup p = new;
    p.run();
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
