// DESCRIPTION: Verilator: Share randc state with a cyclic parent
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

class Leaf;
  randc bit [1:0] value;
  int visits;
  function void post_randomize();
    ++visits;
  endfunction
endclass

class Parent;
  rand Parent links[int];
  rand Leaf leaves[string];
endclass

module t;
  initial begin
    automatic Parent p = new;
    automatic Leaf leaf = new;
    bit [3:0] seen;
    p.links[1] = p;
    p.leaves["x"] = leaf;
    p.leaves["alias"] = leaf;
    repeat (3) begin
      seen = 0;
      for (int i = 0; i < 4; ++i) begin
        if (i % 2 == 0) begin
          if (p.randomize() != 1) $stop;
        end else if (leaf.randomize() != 1) $stop;
        if (seen[leaf.value]) $stop;
        seen[leaf.value] = 1;
      end
      if (seen != '1) $stop;
    end
    if (leaf.visits != 12) $stop;
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
