// DESCRIPTION: Verilator: Verilog Test module
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 Antmicro
// SPDX-License-Identifier: CC0-1.0

class Leaf;
  rand byte unsigned tag;
endclass

class Owned;
  rand Leaf leaf = new;
  rand byte unsigned keys[];
  constraint c {
    keys.size() == 1;
    keys[0] == 8'h17;
    leaf.tag == 8'h29;
  }
endclass

class Sized;
  rand Leaf leaf = new;
  rand byte unsigned values[];
  constraint c { values.size() == 3; leaf.tag == 8'h49; }
endclass

module t;
  initial begin
    automatic Owned o = new;
    automatic Sized s = new;
    bit [7:0] ones[3], zeros[3];
    repeat (10) begin
      if (o.randomize() != 1) $stop;
      if (o.keys.size() != 1) $stop;
      if (o.keys[0] != 8'h17) $stop;
      if (o.leaf.tag != 8'h29) $stop;
    end
    // Resize before filling new elements and preserve the final nested-field solve.
    repeat (32) begin
      s.values.delete();
      if (s.randomize() != 1 || s.values.size() != 3 || s.leaf.tag != 8'h49) $stop;
      foreach (s.values[i]) begin
        ones[i] |= s.values[i];
        zeros[i] |= ~s.values[i];
      end
    end
    foreach (ones[i]) if (ones[i] != '1 || zeros[i] != '1) $stop;
    $write("*-* All Finished *-*\n");
    $finish;
  end
endmodule
