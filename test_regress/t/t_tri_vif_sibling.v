// DESCRIPTION: Verilator: Keep virtual writes independent of wired interface instances
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 Wilson Snyder
// SPDX-License-Identifier: CC0-1.0

interface pins;
  logic clk;
  logic [3:0] csb;
  logic [3:0] solo;
endinterface

class driver;
  virtual pins vif;
  task idle;
    vif.clk <= 0;
    vif.csb <= '1;
    vif.solo <= '1;
  endtask
  task drive(bit [1:0] lane, bit state);
    vif.clk <= state;
    vif.csb[lane] <= !state;
    vif.solo[lane] <= !state;
  endtask
endclass

module sample(input logic clk, input logic cs, output logic [1:0] seen);
  assign seen = {clk, cs};
endmodule

module t;
  pins main_bus();
  pins through_bus();
  logic alternate;
  assign through_bus.clk = alternate;
  assign through_bus.csb[0] = !alternate;
  assign through_bus.csb[3:1] = '1;
  wire clk = main_bus.clk;
  wire solo = main_bus.solo[0];
  wire cs = main_bus.csb[0];
  wire [1:0] seen, other;
  sample a(clk, cs, seen);
  sample b(through_bus.clk, through_bus.csb[0], other);
  driver d;
  int errors;
  task automatic check(bit [1:0] want, bit [1:0] want_other);
    #1;
    if (solo !== want[0]) $fatal(1, "indexed drive lost");
    if (seen !== want || other !== want_other) errors++;
  endtask
  initial begin
    d = new;
    d.vif = main_bus;
    alternate = 1;
    d.idle();
    check(1, 2);
    alternate = 0;
    d.drive(0, 1);
    check(2, 1);
    d.drive(0, 0);
    check(1, 1);
    d.drive(1, 1);
    check(3, 1);
    if (errors != 0) $fatal(1, "lost interface drive");
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
