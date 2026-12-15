// DESCRIPTION: Constrained randc cycles follow a child when its solver or parent changes.
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

class Ticket;
  randc bit [2:0] value;
  constraint legal {value inside {[1:4]};}
endclass

class Child extends Ticket;
endclass

class Parent;
  rand Child child;
endclass

class AliasedTicket;
  randc bit [2:0] value;
  constraint legal {value inside {[1:4]};}
endclass

class TwoHandles;
  rand AliasedTicket a, b;
endclass

class StaticTicket;
  static randc bit [2:0] value;
  constraint legal {value inside {[1:4]};}
endclass

module t;
  task automatic check_draw(Child child, ref bit [7:0] seen);
    if (!(child.value inside {[1:4]}) || seen[child.value]) $stop;
    seen[child.value] = 1;
  endtask

  initial begin
    automatic Child a = new;
    automatic Child b = new;
    automatic Parent left = new;
    automatic Parent right = new;
    automatic AliasedTicket shared = new;
    automatic TwoHandles aliases = new;
    automatic StaticTicket original = new;
    automatic StaticTicket copied_static = new original;
    bit [7:0] seen_a, seen_b, seen_static;
    int ok;
    bit [7:0] seen_shared;
    bit [2:0] detached_value;
    if (aliases.randomize() != 1 || aliases.a != null || aliases.b != null) $stop;
    aliases.a = shared;
    aliases.b = shared;
    for (int step = 0; step < 16; ++step) begin
      if (step % 4 == 0) seen_shared = 0;
      if (step % 2 != 0) ok = shared.randomize();
      else ok = aliases.randomize();
      if (ok != 1 || !(shared.value inside {[1:4]}) || seen_shared[shared.value]) $stop;
      seen_shared[shared.value] = 1;
    end
    // Drop one and then both handles. No solve may retain the detached storage.
    seen_shared = 0;
    aliases.a = null;
    if (aliases.randomize() != 1 || aliases.a != null || aliases.b != shared) $stop;
    seen_shared[shared.value] = 1;
    detached_value = shared.value;
    aliases.b = null;
    if (aliases.randomize() != 1 || shared.value != detached_value) $stop;
    aliases.a = shared;
    repeat (3) begin
      if (aliases.randomize() != 1 || !(shared.value inside {[1:4]})
          || seen_shared[shared.value]) $stop;
      seen_shared[shared.value] = 1;
    end
    if (seen_shared != 8'h1e) $stop;
    right.child = a;
    repeat (4) begin
      seen_a = 0;
      seen_b = 0;
      seen_static = 0;
      for (int step = 0; step < 4; ++step) begin
        left.child = a;
        case (step)
          0, 3: ok = left.randomize();
          1: ok = right.randomize();
          default: ok = a.randomize();
        endcase
        if (ok != 1 || left.child != a || right.child != a) $stop;
        check_draw(a, seen_a);
        begin
          automatic bit [2:0] previous = a.value;
          automatic Child copied = new a;
          repeat (4) begin
            if (copied.randomize() != 1 || a.value != previous) $stop;
          end
          if (a.randomize(null) != 1 || a.value != previous) $stop;
          if (a.randomize() with {value == 7;} != 0 || a.value != previous) $stop;
        end
        left.child = b;
        if (left.randomize() != 1 || left.child != b) $stop;
        check_draw(b, seen_b);
        if (step % 2 == 0) ok = original.randomize();
        else ok = copied_static.randomize();
        if (ok != 1 || !(StaticTicket::value inside {[1:4]}) || seen_static[StaticTicket::value]) $stop;
        seen_static[StaticTicket::value] = 1;
      end
      if (seen_a != 8'h1e || seen_b != 8'h1e) $stop;
    end
    $write("*-* All Finished *-*\n");
    $finish;
  end
endmodule
