// DESCRIPTION: Verilator: Keep nested array names in soft constraints without function ordering
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

class Leaf;
  rand bit [3:0] vals[$];
  function new();
    vals = '{0,0};
  endfunction
  constraint contents {
    foreach (vals[i]) soft vals[i] == 4;
  }
endclass
class Pair;
  rand Leaf a[2];
  function new();
    foreach (a[i]) a[i] = new;
  endfunction
endclass
module t;
  initial begin
    automatic Pair pair_value = new;
    if (pair_value.randomize() != 1) $stop;
    foreach (pair_value.a[i]) begin
      if (pair_value.a[i].vals[0] != 4 || pair_value.a[i].vals[1] != 4) $stop;
    end
    if (pair_value.randomize() with {a[0].vals[1] == 7;} != 1) $stop;
    if (pair_value.a[0].vals[1] != 7 || pair_value.a[0].vals[0] != 4
        || pair_value.a[1].vals[1] != 4) $stop;
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
