// DESCRIPTION: Verilator: Weighted distributions after excluding infeasible values
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

class Packet;
  rand bit [8:0] value, result;
  function automatic bit [8:0] transform(bit [8:0] arg);
    return arg < 150 ? arg + 1 : arg - 3;
  endfunction
  constraint c {
    value dist {100 := 1, 200 := 2, 300 := 5};
    value != 200;
    result == transform(value);
  }
endclass

class RangePacket;
  rand byte unsigned each_value, whole_value;
  constraint c {
    // IEEE 1800-2023 18.5.3: each surviving 102 carries the full range weight.
    each_value > 101;
    whole_value > 101;
    each_value dist {[100:102] := 1, 103 := 1};
    whole_value dist {[100:102] :/ 3, 103 := 1};
  }
endclass

class VariablePacket;
  rand bit [3:0] lo, hi, value;
  constraint c {
    lo == 1;
    hi dist {2 := 1, 4 := 3};
    solve hi before value;
    value dist {[lo:hi] := 1, 15 := 1};
    value == lo || value == 15;
  }
endclass

module t;
  initial begin
    automatic Packet p = new;
    automatic RangePacket r = new;
    automatic VariablePacket v = new;
    int first, per_value, per_range;
    int trials[2], outside_range[2];
    repeat (1200) begin
      if (p.randomize() != 1 || p.result != p.transform(p.value)) $stop;
      if (!(p.value inside {100, 300})) $stop;
      first += int'(p.value == 100);
      if (r.randomize() != 1 || !(r.each_value inside {102, 103})
          || !(r.whole_value inside {102, 103})) $stop;
      per_value += int'(r.each_value == 102);
      per_range += int'(r.whole_value == 102);
      if (v.randomize() != 1 || !(v.value inside {1, 15}) || !(v.hi inside {2, 4})) $stop;
      trials[int'(v.hi == 4)]++;
      outside_range[int'(v.hi == 4)] += int'(v.value == 15);
    end
    if (!(first inside {[145:257]})) $stop;  // 1:5
    if (!(per_value inside {[830:970]}) || !(per_range inside {[830:970]})) $stop;  // 3:1
    // The target's own preference must wait for hi, including when unsized
    // constants widen the distributed value.
    if (!(trials[0] inside {[230:370]})) $stop;
    foreach (trials[i]) begin
      // The singleton carries 1/3 or 1/5 of the realizable mass.
      if (i == 0 && !(100 * outside_range[i] inside {[22 * trials[i]:45 * trials[i]]})) $stop;
      if (i == 1 && !(100 * outside_range[i] inside {[10 * trials[i]:31 * trials[i]]})) $stop;
    end
    $write("*-* All Finished *-*\n");
    $finish;
  end
endmodule
