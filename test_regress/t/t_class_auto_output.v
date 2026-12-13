// DESCRIPTION: Verilator: Initialize automatic class handles on each call
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

class Item;
  int value = 42;
endclass

class Producer;
  task get_item(bit available, output Item result);
    if (available) result = new;
  endtask

  task get_delayed(bit available, output Item result);
    #1;
    if (available) result = new;
  endtask

  function Item get_local(bit available);
    Item entries[2];
    if (available) entries[1] = new;
    return entries[1];
  endfunction
endclass

module t;
  initial begin
    Producer prod;
    Item now_item, later_item, local_item, saved;
    prod = new;
    for (int i = 0; i < 4; ++i) begin
      bit available;
      available = !i[0];
      prod.get_item(available, now_item);
      prod.get_delayed(available, later_item);
      local_item = prod.get_local(available);
      if ((now_item != null) != available) $stop;
      if ((later_item != null) != available) $stop;
      if ((local_item != null) != available) $stop;
      if (available) saved = now_item;
      if (saved.value != 42) $stop;
    end
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
