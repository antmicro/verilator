// DESCRIPTION: An unconstrained randomization retains element references and calls both callbacks
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

class Packet;
  rand int unsigned words[$];
  int pres, posts;

  function void pre_randomize();
    ++pres;
  endfunction
  function void post_randomize();
    ++posts;
  endfunction

  function void check(ref int unsigned slot, input int iteration);
    if (randomize() != 1 || words.size() != 32 || slot != words[7]) $stop;
    slot = 32'h1234_5678 ^ iteration;
    if (words[7] != slot) $stop;
  endfunction
endclass

module t;
  initial begin
    Packet p;
    p = new;
    repeat (32) p.words.push_back(0);
    for (int i = 0; i < 10; ++i) p.check(p.words[7], i);
    if (p.pres != 10 || p.posts != 10) $stop;
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
