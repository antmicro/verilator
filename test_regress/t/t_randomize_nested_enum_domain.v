// DESCRIPTION: Verilator: Check enum domains when randomizing nested objects
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

typedef enum bit [2:0] {First = 2, Last = 5} choice_t;

typedef enum bit [84:0] {
  LowWide  = 85'h0_0000_0000_0000_0000_0007,
  HighWide = 85'h1_0000_0000_0000_0000_0007
} wide_t;

class Leaf;
  rand choice_t choice;
  rand choice_t elements[2];
  rand wide_t wide_elements[$];
  rand bit restrict_choice;
  constraint c { if (restrict_choice) choice == Last; }
endclass

class Base;
  rand bit enabled;
  constraint base_c { enabled == 1; }
endclass

class Pair extends Base;
  rand Leaf a, b;
  rand Leaf rows[];
  function new();
    a = new;
    b = new;
    rows = new[2];
    foreach (rows[i]) rows[i] = new;
  endfunction
endclass

module t;
  initial begin
    int slot;
    Pair pair;
    slot = 1;
    pair = new;
    repeat (20) begin
      if (pair.randomize() with {
            a.restrict_choice == 0;
            b.restrict_choice == 0;
            a.choice != b.choice;
          } == 0) $stop;
      if (!pair.enabled) $stop;
      if (!(pair.a.choice inside {First, Last}) || !(pair.b.choice inside {First, Last})
          || pair.a.choice == pair.b.choice) $stop;
    end
    pair.a.wide_elements.push_back(LowWide);
    if (pair.randomize() with {a.elements[1] != First; a.elements[1] != Last;} != 0) $stop;
    if (pair.randomize() with {
          a.elements[0] == Last; b.elements[0] == First; a.wide_elements[0] == HighWide;
        } == 0) $stop;
    if (pair.a.elements[0] != Last || pair.b.elements[0] != First
        || pair.a.wide_elements[0] != HighWide) $stop;
    if (!(pair.a.elements[1] inside {First, Last}) || !(pair.b.elements[1] inside {First, Last})) $stop;
    if (pair.randomize() with {rows[slot].choice != First; rows[slot].choice != Last;} != 0) $stop;
    if (pair.randomize() with {
          rows[slot].elements[0] != First; rows[slot].elements[0] != Last;
        } != 0) $stop;
    if (pair.randomize() with {rows[slot].choice == First; rows[0].choice == Last;} == 0) $stop;
    if (pair.rows[slot].choice != First || pair.rows[0].choice != Last) $stop;
    pair.rows[slot].choice = choice_t'(7);
    pair.rows[slot].choice.rand_mode(0);
    if (pair.randomize() with {rows[slot].choice == choice_t'(7);} == 0) $stop;
    if (pair.rows[slot].choice != choice_t'(7)) $stop;
    pair.rows[slot].choice.rand_mode(1);
    if (pair.randomize() with {rows[slot].choice == choice_t'(7);} != 0) $stop;
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
