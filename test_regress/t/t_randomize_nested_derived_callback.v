// DESCRIPTION: Verilator: Dispatch a nested randomization callback to its dynamic class
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

class Item;
  rand bit value;
endclass
class Base;
endclass
class Config extends Base;
  rand Item item;
  int pre_calls;
  int post_calls;
  function void pre_randomize();
    ++pre_calls;
    item = new;
  endfunction
  function void post_randomize();
    ++post_calls;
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
    for (int i = 1; i <= 2; i++) begin
      if (owner.randomize() != 1 || cfg.item == null) $stop;
      if (cfg.pre_calls != i || cfg.post_calls != i) $stop;
    end
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
