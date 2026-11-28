// DESCRIPTION: Verilator: Constraints on neighboring integral array elements
//
// This file ONLY is placed under the Creative Commons Public Domain
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

class Sample;
  rand bit [4:0] values[$];
  bit ordered = 1;
  constraint c {
    values.size() == 18;
    if (ordered) {
      foreach (values[i])
        if (i > 0) values[i] > values[i-1];
    }
  }
endclass

class SignedSample;
  rand bit signed [3:0] values[];
  constraint c {
    values.size() == 6;
    foreach (values[i])
      if (i > 0) values[i] > values[i-1];
    values[0] == -7;
  }
endclass

class PartialSample;
  rand bit [2:0] weak_order[$], partial_order[$];
  rand bit [35:0] wide_order[];
  constraint c {
    weak_order.size() == 8;
    partial_order.size() == 8;
    wide_order.size() == 3;
    foreach (weak_order[i])
      if (i > 0) weak_order[i] >= weak_order[i-1];
    foreach (partial_order[i])
      if (i > 1) partial_order[i] > partial_order[i-1];
    foreach (wide_order[i])
      if (i > 0) wide_order[i] > wide_order[i-1];
  }
endclass

class Pair;
  rand Sample first, second;
  function new;
    first = new;
    second = first;
  endfunction
endclass

module t;
  initial begin
    automatic Pair pair = new;
    automatic SignedSample signed_sample = new;
    automatic PartialSample partial_sample = new;
    if (0 == pair.randomize() with {first.values[0] == 6; second.values[17] == 31;}) $stop;
    foreach (pair.first.values[i])
      if (i > 0 && pair.first.values[i] <= pair.first.values[i-1]) $stop;
    if (pair.first.values[0] != 6 || pair.second.values[17] != 31) $stop;
    pair.second = new;
    if (0 == pair.randomize() with {first.values[0] == 0; second.values[0] == 2;}) $stop;
    if (pair.first.values[0] != 0 || pair.second.values[0] != 2) $stop;
    pair.first.values.rand_mode(0);
    if (0 == pair.randomize() with {second.values[0] == 3;}) $stop;
    if (pair.first.values[0] != 0 || pair.second.values[0] != 3) $stop;
    pair.second.ordered = 0;
    if (0 == pair.second.randomize() with {foreach (values[i]) values[i] == 0;}) $stop;
    pair.second.ordered = 1;
    pair.second.c.constraint_mode(0);
    if (0 == pair.second.randomize() with {foreach (values[i]) values[i] == 0;}) $stop;
    pair.second.c.constraint_mode(1);
    if (0 == pair.second.randomize()) $stop;
    foreach (pair.second.values[i])
      if (i > 0 && pair.second.values[i] <= pair.second.values[i-1]) $stop;
    if (0 == signed_sample.randomize()) $stop;
    foreach (signed_sample.values[i])
      if (i > 0 && signed_sample.values[i] <= signed_sample.values[i-1]) $stop;
    if (signed_sample.values[0] != -7) $stop;
    if (0 == partial_sample.randomize() with {
      foreach (weak_order[i]) weak_order[i] == 0;
      partial_order[0] == 7;
      partial_order[1] == 0;
      wide_order[0] == 36'hf00000000;
      wide_order[2] == 36'hfffffffff;
    }) $stop;
    if (partial_sample.partial_order[0] != 7 || partial_sample.partial_order[1] != 0) $stop;
    if (partial_sample.wide_order[1] <= 36'hf00000000
        || partial_sample.wide_order[1] >= 36'hfffffffff) $stop;
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
