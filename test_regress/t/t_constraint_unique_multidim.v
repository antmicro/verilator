// DESCRIPTION: Verilator: Verilog Test module
//
// This file ONLY is placed under the Creative Commons Public Domain
// SPDX-FileCopyrightText: 2026 Verilator Authors
// SPDX-License-Identifier: CC0-1.0

class packet;
  rand bit [1:0] grid[2][2];
  constraint distinct_elements { unique {grid}; }
endclass

module t;
  class guarded_group;
    rand bit enabled;
    rand bit [3:0] fixed_values[-1:0][3:2];
    rand bit [3:0] by_key[int][$];
    rand bit [3:0] extra[];
    int length;

    constraint groups {
      extra.size() == length;
      if (enabled) unique {fixed_values, by_key, extra};
    }
  endclass

  task automatic check_guarded;
    guarded_group c = new;
    int success;
    bit [15:0] hits;
    c.by_key[-13] = '{1, 2};
    c.by_key[31] = '{3};
    c.length = 1;
    success = c.randomize() with {enabled == 1; fixed_values[-1][3] == 6; by_key[31][0] == 6;};
    if (success != 0) $stop;
    success = c.randomize() with {enabled == 0; fixed_values[-1][3] == 6; by_key[31][0] == 6;};
    if (success != 1) $stop;
    for (int n=0; n<=4; n++) begin
      c.length = n;
      if (c.randomize() with {enabled == 1;} != 1 || c.extra.size() != n) $stop;
      hits=0;
      foreach (c.fixed_values[i,j]) begin
        if (hits[c.fixed_values[i][j]]) $stop; hits[c.fixed_values[i][j]]=1;
      end
      foreach (c.by_key[k,j]) begin
        if (hits[c.by_key[k][j]]) $stop; hits[c.by_key[k][j]]=1;
      end
      foreach (c.extra[i]) begin
        if (hits[c.extra[i]]) $stop; hits[c.extra[i]]=1;
      end
    end
  endtask

  typedef enum {FIRST = 2, LAST = 5} kind_t;
  bit [1:0] values[kind_t][];
  bit seen[4];

  initial begin
    automatic packet p = new;
    if (p.randomize() != 1) $stop;
    foreach (p.grid[i,j]) begin
      if (seen[p.grid[i][j]]) $stop;
      seen[p.grid[i][j]] = 1;
    end
    if (p.randomize() with {grid[0][0] == grid[1][0];} != 0) $stop;

    seen = '{default:0};
    values[FIRST] = new[2];
    values[LAST] = new[2];
    if (std::randomize(values) with {unique {values};} != 1) $stop;
    foreach (values[i,j]) begin
      if (seen[values[i][j]]) $stop;
      seen[values[i][j]] = 1;
    end
    values[LAST] = new[3];
    if (std::randomize(values) with {unique {values};} != 0) $stop;
    check_guarded();
    $write("*-* All Finished *-*\n");
    $finish;
  end
endmodule
