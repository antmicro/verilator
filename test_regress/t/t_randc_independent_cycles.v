// DESCRIPTION: Independent randc members wrap at their own feasible domain sizes.
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

class Item;
  randc bit [2:0] narrow, wide;
  constraint ranges {
    narrow inside {[0 : 1]};
    wide inside {[0 : 3]};
  }
endclass

class OrderedItem extends Item;
  rand bit [1:0] first, second;
  constraint ordering {
    solve first before second;
    first == wide[1:0];
    second == ~first;
  }
endclass

module t;
  task automatic exercise(Item item, bit inline_solve);
    bit [1:0] narrow_seen;
    bit [3:0] wide_seen;
    int ok;
    for (int i = 0; i < 12; ++i) begin
      if (i % 2 == 0) narrow_seen = 0;
      if (i % 4 == 0) wide_seen = 0;
      if (inline_solve) begin
        ok = item.randomize() with {wide != 7;};
      end
      else begin
        ok = item.randomize();
      end
      if (ok != 1 || item.narrow > 1 || item.wide > 3) $stop;
      if (narrow_seen[item.narrow[0]] || wide_seen[item.wide[1:0]]) $stop;
      narrow_seen[item.narrow[0]] = 1;
      wide_seen[item.wide[1:0]] = 1;
      if (i % 4 == 0) begin
        automatic bit [2:0] previous_narrow = item.narrow;
        automatic bit [2:0] previous_wide = item.wide;
        if (item.randomize(null) != 1) $stop;
        if (item.randomize() with {wide == 7;} != 0) $stop;
        if (item.narrow != previous_narrow || item.wide != previous_wide) $stop;
      end
    end
  endtask

  task automatic exercise_freeze(Item item);
    bit [2:0] held;
    bit [3:0] wide_seen;
    if (item.randomize() != 1) $stop;
    held = item.narrow;
    wide_seen[item.wide[1:0]] = 1;
    item.narrow.rand_mode(0);
    repeat (2) begin
      if (item.randomize() != 1 || item.narrow != held || wide_seen[item.wide[1:0]]) $stop;
      wide_seen[item.wide[1:0]] = 1;
    end
    item.narrow.rand_mode(1);
    if (item.randomize() != 1 || item.narrow == held || wide_seen[item.wide[1:0]]) $stop;
  endtask

  initial begin
    automatic Item frozen = new;
    automatic Item flat = new;
    automatic Item inlined = new;
    automatic OrderedItem ordered = new;
    exercise_freeze(frozen);
    exercise(flat, 0);
    exercise(inlined, 1);
    exercise(ordered, 0);
    if (ordered.first != ordered.wide[1:0] || ordered.second != ~ordered.first) $stop;
    $write("*-* All Finished *-*\n");
    $finish;
  end
endmodule
