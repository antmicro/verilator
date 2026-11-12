// DESCRIPTION: Verilator: Check scope randomization with dynamic array sizes
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

class SizeControl;
  bit enabled;
endclass

class BoundedPacket;
  rand int words[$:2];
  int length;
  constraint size_rule { words.size() == length; }
endclass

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
  bit choice;
  SizeControl control;
  BoundedPacket packet;

  function automatic bit select_size(bit flag);
    return flag;
  endfunction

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
    // A guarded unique constraint sees the resized queue even when its guard is solved.
    values_bit = '{0, 1, 0, 1};
    if (std::randomize(values_bit, choice) with {
          choice == 1;
          values_bit.size() == 2;
          if (choice) unique {values_bit};
        } != 1) $stop;
    if (values_bit.size() != 2 || values_bit[0] == values_bit[1]) $stop;
    values_bit = '{1, 0};
    if (std::randomize(values_bit) with {
          values_bit.size() == 3;
          if (choice) unique {values_bit};
        } != 0) $stop;
    if (values_bit != '{1, 0}) $stop;
    if (std::randomize(bounded) with { bounded.size() == 4; } != 0) $stop;
    if (bounded.size() != 1 || bounded[0] != 9) $stop;
    enable_size = 0;
    if (!bit'(std::randomize(bounded) with {if (enable_size) bounded.size() == 2;})) $stop;
    if (bounded.size() != 1) $stop;
    enable_size = 1;
    if (!bit'(std::randomize(bounded) with {
          if (enable_size) bounded.size() == 2;
          foreach (bounded[i]) bounded[i] == 7 + bounded.size() + i;
        })) $stop;
    if (bounded.size() != 2 || bounded[0] != 9 || bounded[1] != 10) $stop;
    if (!bit'(std::randomize(bounded) with { bounded.size() == 1 || bounded.size() == 3; })) $stop;
    if (!(bounded.size() inside {1, 3})) $stop;

    // A disjunction of ranges can resize the queue. An independent alternative
    // that is already true leaves its previous extent available to element solving.
    for (int step = 0; step < 2; ++step) begin
      bounded = '{9, 10};
      enable_size = step[0];
      if (!bit'(std::randomize(bounded) with {
            !enable_size || bounded.size() < 2 || bounded.size() > 2;
            foreach (bounded[i]) bounded[i] == 9 + i;
          })) $stop;
      if (enable_size ? bounded.size() == 2 : bounded.size() != 2) $stop;
      foreach (bounded[i]) if (bounded[i] != 9 + i) $stop;
    end
    bounded = '{9, 10};
    if (!bit'(std::randomize(bounded) with {
          soft ((64'sd3 <= longint'(bounded.size()) && bounded.size() <= 3) || 1 >= bounded.size());
        })) $stop;
    if (!(bounded.size() inside {[0:1], 3})) $stop;

    // When the element arm conflicts with foreach, a feasible size arm is required.
    bounded = '{9, 10};
    if (!bit'(std::randomize(bounded) with {
          bounded.size() == 3 || bounded[0] == 42;
          foreach (bounded[i]) bounded[i] == 11;
        })) $stop;
    if (bounded != '{11, 11, 11}) $stop;
    bounded = {};
    if (!bit'(std::randomize(bounded) with {
          soft (bounded[0] == 42 || bounded.size() == 2);
          foreach (bounded[i]) bounded[i] == 11;
        })) $stop;
    if (bounded != '{11, 11}) $stop;
    bounded = '{9, 10};
    if (!bit'(std::randomize(bounded) with {
          bounded.size() == 3 || bounded[0] == 42;
          foreach (bounded[i]) bounded[0] == 11;
        })) $stop;
    if (bounded.size() != 3 || bounded[0] != 11) $stop;

    // The guard sees solver-selected elements. A false state guard must also
    // short-circuit before the index is read from the class handle.
    for (int step = 0; step < 2; ++step) begin
      control = null;
      if (step != 0) begin
        control = new;
        control.enabled = 1;
      end
      bounded = '{9, 10};
      if (!bit'(std::randomize(bounded) with {
            if (control != null && bounded[int'(control.enabled)] == 11) soft bounded.size() == 3;
            foreach (bounded[i]) bounded[i] == 11;
          })) $stop;
      if (bounded.size() != 2 + step) $stop;
      bounded = '{9, 10};
      if (!bit'(std::randomize(bounded, choice) with {
            choice == 0;
            choice || control == null || bounded[int'(control.enabled)] != 11 || bounded.size() == 3;
            foreach (bounded[i]) bounded[i] == 11;
          })) $stop;
      if (bounded.size() != 2 + step) $stop;
    end

    // A retained soft size resizes the queue. A discarded one preserves its length.
    if (!bit'(std::randomize(bounded) with { soft bounded.size() == 2; })) $stop;
    if (bounded.size() != 2) $stop;
    if (!bit'(std::randomize(bounded) with { soft bounded.size() == 5; })) $stop;
    if (bounded.size() != 2) $stop;

    for (int step = 0; step < 4; ++step) begin
      enable_size = step[0];
      bounded = '{9};
      items = '{3};
      choice = !enable_size;
      if (!bit'(std::randomize(bounded, items, choice) with {
            choice == enable_size;
            items.size() == int'(choice);
            if (select_size(choice) && items.size() != 0) bounded.size() == 2;
          })) $stop;
      if (choice != enable_size || items.size() != int'(enable_size)
          || bounded.size() != (enable_size ? 2 : 1)) $stop;
      if (!bit'(std::randomize(bounded) with {
            if (items.size() > 0) {soft bounded.size() == 3;}
          })) $stop;
      if (bounded.size() != (enable_size ? 3 : 1)) $stop;
      control = null;
      if (enable_size) begin
        control = new;
        control.enabled = 1;
      end
      bounded = '{9};
      if (!bit'(std::randomize(bounded) with {
            if (control != null) {
              if (select_size(control.enabled)) bounded.size() == 2;
            }
          })) $stop;
      if (bounded.size() != (enable_size ? 2 : 1)) $stop;
    end

    // The loop chooses a size only when it has an iteration. A disabled soft
    // names its operand, while the other soft constraints keep their priority.
    for (int step = 0; step < 2; ++step) begin
      items.delete();
      bounded = '{9};
      if (step != 0) items = '{2, 3};
      if (!bit'(std::randomize(bounded) with {
            foreach (items[i]) soft bounded.size() == items[i];
          })) $stop;
      if (bounded.size() != (step != 0 ? 3 : 1)) $stop;
      if (!bit'(std::randomize(bounded, length) with {
            soft bounded.size() == 2;
            soft length == 42;
            disable soft length;
          })) $stop;
      if (bounded.size() != 2) $stop;
      if (!bit'(std::randomize(bounded) with {disable soft bounded;})) $stop;
      if (bounded.size() != 2) $stop;
    end

    // Only the chosen size branch may observe the state object.
    for (int step = 0; step < 2; ++step) begin
      enable_size = step[0];
      control = null;
      if (enable_size) begin
        control = new;
        control.enabled = 1;
      end
      bounded = '{9};
      items = '{13};
      if (!bit'(std::randomize(bounded, items) with {
            if (enable_size) bounded.size() == 3; else bounded.size() == 1;
            if (bounded.size() == 3) items.size() == 1 + int'(control.enabled);
          })) $stop;
      if (bounded.size() != (enable_size ? 3 : 1)
          || items.size() != (enable_size ? 2 : 1)) $stop;
    end

    // The second element of each array constrains the length of the other.
    // The feasible lengths are 2 and 3. An inconsistent total preserves both arrays.
    for (int trial = 0; trial < 12; ++trial) begin
      int total, ok;
      total = 5 + int'(trial[0]);
      if (total == 5) begin
        values = new[0];
        items.delete();
      end else begin
        values = '{31};
        items = '{71, 73};
      end
      ok = std::randomize(values, items) with {
        values.size() + items.size() == total;
        values.size() >= 2;
        items.size() >= 2;
        foreach (values[i]) {
          values[i] == i + 2;
          (i == 1) -> items.size() == values[i];
        }
        foreach (items[j]) {
          items[j] == j + 1;
          (j == 1) -> values.size() == items[j];
        }
      };
      if (total == 5) begin
        if (ok != 1 || values.size() != 2 || items.size() != 3) $stop;
        foreach (values[i]) if (values[i] != i + 2) $stop;
        foreach (items[j]) if (items[j] != j + 1) $stop;
      end else begin
        if (ok != 0 || values.size() != 1 || items.size() != 2) $stop;
        if (values[0] != 31 || items[0] != 71 || items[1] != 73) $stop;
      end
    end

    // Class, inline and scope size constraints all honor the declared queue capacity.
    packet = new;
    for (int inline_rule = 0; inline_rule < 2; ++inline_rule) begin
      packet.size_rule.constraint_mode(inline_rule == 0);
      for (int n = -1; n <= 4; ++n) begin
        int ok;
        packet.length = n;
        packet.words = '{31, 73};
        if (inline_rule != 0) ok = packet.randomize() with {words.size() == local::n;};
        else ok = packet.randomize();
        if (n >= 0 && n <= 3) begin
          if (ok != 1 || packet.words.size() != n) $stop;
        end else begin
          if (ok != 0 || packet.words.size() != 2) $stop;
          if (packet.words[0] != 31 || packet.words[1] != 73) $stop;
        end
      end
    end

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
