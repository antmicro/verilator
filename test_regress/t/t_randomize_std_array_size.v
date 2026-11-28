// DESCRIPTION: Verilator: Check scope randomization with dynamic array sizes
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

module t;
  int values[];
  int items[$];
  int unchanged[] = '{11, 13};
  int length;
  bit values_bit[$] = '{0, 1, 0, 1};
  int bounded[$:2] = '{9};
  bit [96:0] wide[];
  bit [96:0] seen_zero, seen_one;
  bit enable_size;

  initial begin
    for (int n = 1; n <= 4; n++) begin
      length = n;
      if (std::randomize(values, items) with {
            values.size() == length;
            items.size() == unchanged.size();
            unique {values};
            values.sum() > 0;
            foreach (values[i]) values[i] inside {[1:4]};
            foreach (items[i]) items[i] == i + 17;
          } == 0) $stop;
      if (values.size() != n || items.size() != 2 || items[0] != 17 || items[1] != 18) $stop;
      foreach (values[i]) begin
        if (!(values[i] inside {[1:4]})) $stop;
        foreach (values[j]) if (i != j && values[i] == values[j]) $stop;
      end
    end
    if (unchanged.size() != 2 || unchanged[0] != 11 || unchanged[1] != 13) $stop;
    items = '{7};
    if (std::randomize(items) with {
          items.size() == 3;
          foreach (items[i]) {items[i] == 0; if (i == 2) items[i] == 1;}
        } != 0) $stop;
    if (items.size() != 1 || items[0] != 7) $stop;
    // Old elements above the new upper bound do not participate in this solve.
    if (!bit'(std::randomize(values_bit) with {
          values_bit.size() == 1;
          unique {values_bit};
          foreach (values_bit[i]) { values_bit[i] == 0; if (i > 0) values_bit[i] == 1; }
        })) $stop;
    if (values_bit.size() != 1 || values_bit[0]) $stop;
    if (std::randomize(bounded) with { bounded.size() == 4; } != 0) $stop;
    if (bounded.size() != 1 || bounded[0] != 9) $stop;
    enable_size = 0;
    if (!bit'(std::randomize(bounded) with {if (enable_size) bounded.size() == 2;})) $stop;
    if (bounded.size() != 1) $stop;
    // A size-only solve still randomizes the full width of each new element.
    repeat (32) begin
      wide.delete();
      if (!bit'(std::randomize(wide) with { wide.size() == 2; })) $stop;
      if (wide.size() != 2) $stop;
      foreach (wide[i]) begin
        seen_zero |= ~wide[i];
        seen_one |= wide[i];
      end
    end
    if (seen_zero != '1 || seen_one != '1) $stop;
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
