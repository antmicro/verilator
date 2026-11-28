// DESCRIPTION: Verilator: Solve constraints on objects reached through associative arrays
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

class Node;
  rand Node links[int];
  rand bit [1:0] value;
  int pre_count, post_count;

  constraint step {foreach (links[k]) if (links[k] != null) links[k].value == 2'(value + 1);}

  function void pre_randomize();
    ++pre_count;
  endfunction
  function void post_randomize();
    ++post_count;
  endfunction
endclass

class Leaf;
  rand bit [7:0] value;
  int target;
  constraint contents {value == 8'(target);}
endclass

class Root;
  rand Leaf leaves[string];
endclass

module t;
  initial begin
    Node nodes[4];
    automatic Root root = new;
    automatic Leaf left = new, right = new;
    int ok;
    foreach (nodes[i]) nodes[i] = new;
    foreach (nodes[i]) begin
      nodes[i].links[-7] = nodes[(i + 1) % 4];
      nodes[i].links[31] = nodes[(i + 1) % 4];
      nodes[i].links[9] = null;
    end
    ok = nodes[0].randomize() with {value == 0;};
    if (ok != 1) $stop;
    foreach (nodes[i]) begin
      if (nodes[i].value != 2'(i)) $stop;
      if (nodes[i].pre_count != 1 || nodes[i].post_count != 1) $stop;
    end

    // A conflicting closing edge must fail and preserve all previous values.
    nodes[3].links[5] = nodes[1];
    ok = nodes[0].randomize() with {value == 2;};
    if (ok != 0) $stop;
    foreach (nodes[i]) if (nodes[i].value != 2'(i)) $stop;

    left.target = 9;
    right.target = 251;
    root.leaves["left"] = left;
    root.leaves["right"] = right;
    ok = root.randomize();
    if (ok != 1 || left.value != 9 || right.value != 251) $stop;
    ok = root.randomize() with {leaves["left"].value == 1;};
    if (ok != 0 || left.value != 9 || right.value != 251) $stop;
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
