// DESCRIPTION: Verilator: Apply a distribution to the complete constraint expression
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

class Item;
  rand bit [3:0] mask;
  rand bit [1:0] left_value, right_value;
  rand bit x, y;
  bit choose_left;
  bit enable;

  constraint c {
    $countones(mask) == 1 dist {1'b1 := 1, 1'b0 := 0};
    left_value != 0 && right_value != 0 dist {1'b1 := 1};
    x <-> y dist {1'b0 := 1};
    enable -> choose_left ? left_value : right_value dist {2'd2 := 1};
  }
endclass

module t;
  initial begin
    Item item;
    item = new;
    for (int i = 0; i < 4; ++i) begin
      item.choose_left = i[0];
      item.enable = i[1];
      if (item.randomize() != 1) $stop;
      if (!$onehot(item.mask) || item.left_value == 0 || item.right_value == 0) $stop;
      if (item.x == item.y) $stop;
      if (item.enable && (item.choose_left ? item.left_value : item.right_value) != 2) $stop;
    end
    item.enable = 0;
    if (item.randomize() with {left_value == 1; right_value == 3;} != 1) $stop;
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
