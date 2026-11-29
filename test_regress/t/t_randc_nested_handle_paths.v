// DESCRIPTION: Aliased and detached rand handles share only live solver fields.
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

class Ticket;
  randc bit [2:0] value;
  constraint legal {value inside {[1:4]};}
endclass

class Pair;
  rand Ticket a, b;
  bit pin_values;
  constraint pins {
    if (pin_values) {
      a.value == 1;
      b.value == 2;
    }
  }
endclass

class Root;
  rand Pair p;
endclass

module t;
  task automatic exercise(string mode);
    automatic Ticket item = new;
    automatic Ticket other = new;
    automatic Pair pair_ = new;
    automatic Root root = new;
    bit [2:0] previous;
    bit [7:0] seen;
    if (item.randomize() != 1) $stop;
    if (mode == "conflict" || mode == "distinct") begin
      pair_.a = item;
      pair_.b = mode == "conflict" ? item : other;
      pair_.pin_values = 1;
      previous = item.value;
      if (mode == "conflict") begin
        if (pair_.randomize() != 0) $fatal(1, "Conflicting pins on one field succeeded");
        if (item.value != previous) $fatal(1, "Failed solve changed the field");
      end else if (pair_.randomize() != 1 || item.value != 1 || other.value != 2) $stop;
    end else if (mode == "detach") begin
      seen[item.value] = 1;
      if (root.randomize() != 1 || root.p != null) $stop;
      root.p = pair_;
      pair_.a = item;
      for (int step = 0; step < 3; ++step) begin
        if (root.randomize() != 1 || !(item.value inside {[1:4]}) || seen[item.value]) $stop;
        seen[item.value] = 1;
        previous = item.value;
        if (step == 1) root.p = null;
        else pair_.a = null;
        if (root.randomize() != 1 || item.value != previous) $stop;
        root.p = pair_;
        pair_.a = item;
      end
      if (seen != 8'h1e) $stop;
    end else $stop;
  endtask

  initial begin
    exercise("conflict");
    exercise("distinct");
    exercise("detach");
    $write("*-* All Finished *-*\n");
    $finish;
  end
endmodule
