// DESCRIPTION: Verilator: Preserve constrained arrays reached through a derived rand handle
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

class Lane;
  rand bit enabled;
  rand bit [3:0] channel[];
  constraint shape {
    channel.size() == (enabled ? 4 : 0);
    foreach (channel[i]) channel[i] < 8;
  }
endclass
class Base;
endclass
class Config extends Base;
  rand Lane lane;
  bit [3:0] requested;
  constraint request {
    lane.enabled == 1;
    lane.channel.size() == 4;
    foreach (lane.channel[i]) lane.channel[i] == requested;
  }
  function void pre_randomize();
    lane = new;
  endfunction
endclass
class Owner;
  rand Base cfg;
endclass
module t;
  initial begin
    automatic Owner owner = new;
    automatic Config cfg = new;
    owner.cfg = cfg;
    for (int i = 0; i < 8; i++) begin
      cfg.requested = 4'(i);
      if (owner.randomize() != 1) $stop;
      if (cfg.lane == null || cfg.lane.channel.size() != 4) $stop;
      foreach (cfg.lane.channel[j]) if (cfg.lane.channel[j] != 4'(i)) $stop;
    end
    cfg.requested = 9;
    if (owner.randomize() != 0) $stop;
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
