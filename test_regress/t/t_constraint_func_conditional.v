// DESCRIPTION: Verilator: Conditional function returns in constraints
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

class Item;
  rand int signed x, result;

  virtual function int choose(int v);
    if (v < 0) return v - 4;
    if (v < 5) begin
      if (v == 3) return 17;
      else return 2 ** v;
    end else return -v;
  endfunction

  constraint c { result == choose(x); }
endclass

class Derived extends Item;
  rand bit enabled;
endclass

module t;
  initial begin
    static Derived item = new;
    for (int i = -3; i <= 8; ++i) begin
      int expected;
      if (i < 0) expected = i - 4;
      else if (i == 3) expected = 17;
      else if (i < 5) expected = 1 << i;
      else expected = -i;
      if (item.randomize() with {x == local::i;} != 1) $stop;
      if (item.x != i || item.result != expected) $stop;
    end
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
