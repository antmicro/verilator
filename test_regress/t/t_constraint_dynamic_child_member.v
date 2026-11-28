// DESCRIPTION: Verilator: Class member access in polymorphic child constraints
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

class Base;
  rand int marker;
endclass

class QueueItem extends Base;
  rand byte values[$:8];
  byte count = 3;
  function byte offset();
    return 5;
  endfunction
  constraint shape {
    values.size() == int'(count);
    foreach (values[i]) values[i] == byte'(i + int'(offset()));
  }
endclass

class Other extends Base;
  rand int data;
  constraint shape {data == 42;}
endclass

class Holder;
  rand Base child;
  rand bit flag;
  constraint fields {
    flag == 1;
    if (child != null) child.marker == 7;
  }
endclass

module t;
  initial begin
    automatic Holder holder = new;
    automatic QueueItem item = new;
    automatic Other other = new;

    if (holder.randomize() != 1 || holder.flag != 1) $stop;
    holder.child = other;
    if (holder.randomize() != 1 || other.marker != 7 || other.data != 42) $stop;
    holder.child = item;
    if (holder.randomize() != 1 || item.values.size() != 3 || item.values[2] != 7) $stop;
    item.count = 1;
    if (holder.randomize() != 1 || item.values.size() != 1 || item.values[0] != 5) $stop;
    holder.child = new;
    if (holder.randomize() != 1 || holder.child.marker != 7 || item.values.size() != 1) $stop;
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
