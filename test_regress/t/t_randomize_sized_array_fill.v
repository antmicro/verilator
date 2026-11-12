// DESCRIPTION: Verilator: A size constraint creates new array elements that must receive
// random values even when a different array or a nested object is constrained.
// The final solution must retain the length used to allocate the array.
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

class Batch;
  rand byte unsigned keys[], samples[];
  constraint sizes {
    keys.size() == 1;
    samples.size() == 3;
  }
endclass

module t;
  initial begin
    bit [2:0] seen;
    repeat (12) begin
      automatic Batch a = new;
      if (a.randomize() with {keys[0] == 8'h31;} != 1 || a.keys[0] != 8'h31) $stop;
      if (a.samples.size() != 3) $stop;
      foreach (a.samples[i]) seen[i] |= a.samples[i] != 0;
    end
    if (!(&seen)) $stop;
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
