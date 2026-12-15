// DESCRIPTION: Verilator: Verilog Test module
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 Antmicro
// SPDX-License-Identifier: CC0-1.0

class Item;
  rand int value;
endclass

class Holder;
  rand Item items[];
  rand Item queued[$];
  rand Item fixed_items[2];
  constraint values {
    foreach (items[i]) items[i].value == 3 + i;
    foreach (queued[i]) queued[i].value == 5 + i;
    foreach (fixed_items[i]) fixed_items[i].value == 7 + i;
  }
  function new();
    items = new[2];
    foreach (items[i]) begin
      Item item = new;
      items[i] = new;
      fixed_items[i] = new;
      queued.push_back(item);
    end
  endfunction
endclass

class Container;
  rand Holder h;
  function new();
    h = new;
  endfunction
endclass

module t;
  Container c;
  initial begin
    c = new;
    if (c.randomize() != 1) $stop;
    c.h.items.rand_mode(0);
    c.h.queued.rand_mode(0);
    c.h.fixed_items.rand_mode(0);
    repeat (3) begin
      if (c.randomize() != 1) $stop;
      foreach (c.h.items[i]) begin
        if (c.h.items[i].value != 3+i || c.h.queued[i].value != 5+i
            || c.h.fixed_items[i].value != 7+i) $stop;
      end
    end
    c.h.items[1].value = 0;
    if (c.randomize() != 0 || c.h.items[1].value != 0) $stop;
    c.h.items.rand_mode(1);
    if (c.randomize() != 1 || c.h.items[1].value != 4) $stop;
    c.h.queued[1].value = 0;
    if (c.randomize() != 0 || c.h.queued[1].value != 0) $stop;
    c.h.queued.rand_mode(1);
    if (c.randomize() != 1 || c.h.queued[1].value != 6) $stop;
    c.h.fixed_items[1].value = 0;
    if (c.randomize() != 0 || c.h.fixed_items[1].value != 0) $stop;
    c.h.fixed_items.rand_mode(1);
    if (c.randomize() != 1 || c.h.fixed_items[1].value != 8) $stop;
    $write("*-* All Finished *-*\n");
    $finish;
  end
endmodule
