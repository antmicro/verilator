// DESCRIPTION: Verilator: Element widths of nested random object fields
//
// This file ONLY is placed under the Creative Commons Public Domain
// SPDX-FileCopyrightText: 2026 Antmicro
// SPDX-License-Identifier: CC0-1.0

class Annotation;
endclass

class Lane;
  rand bit [3:0] channels[];
  rand bit [10:0] tokens[$];
  rand bit [15:0] delays[4:2];
  rand bit [7:0] samples[-1:0][3:2];
  rand Annotation annotations[2];
  bit contradictory;
  constraint contents {
    channels.size() == 2;
    tokens.size() == 2;
    foreach (channels[i]) channels[i] == 4'hd;
    foreach (tokens[i]) tokens[i] == 11'h4e1;
    foreach (delays[i]) delays[i] == 16'(100 + i);
    foreach (samples[i,j]) samples[i][j] == 8'(2 * (i + 1) + j);
    if (contradictory) channels[0] == 0;
  }
endclass

class Base;
endclass

class Config extends Base;
  rand Lane lanes[2];
  function new;
    foreach (lanes[i]) lanes[i] = new;
  endfunction
endclass

class Owner;
  rand Base cfg;
endclass

module t;
  initial begin
    automatic Owner owner = new;
    automatic Config cfg = new;
    if (cfg.randomize() != 1) $stop;
    foreach (cfg.lanes[i]) begin
      foreach (cfg.lanes[i].annotations[j])
        if (cfg.lanes[i].annotations[j] != null) $stop;
      foreach (cfg.lanes[i].delays[j])
        if (cfg.lanes[i].delays[j] != 16'(100 + j)) $stop;
      foreach (cfg.lanes[i].samples[j,k])
        if (cfg.lanes[i].samples[j][k] != 8'(2 * (j + 1) + k)) $stop;
    end
    owner.cfg = cfg;
    if (owner.randomize() != 1) $stop;
    foreach (cfg.lanes[i]) begin
      if (cfg.lanes[i].channels.size() != 2 || cfg.lanes[i].tokens.size() != 2) $stop;
      foreach (cfg.lanes[i].channels[j])
        if (cfg.lanes[i].channels[j] != 4'hd) $stop;
      foreach (cfg.lanes[i].tokens[j])
        if (cfg.lanes[i].tokens[j] != 11'h4e1) $stop;
    end
    cfg.lanes[1].contradictory = 1;
    if (owner.randomize() != 0) $stop;
    $write("*-* All Finished *-*\n");
    $finish;
  end
endmodule
