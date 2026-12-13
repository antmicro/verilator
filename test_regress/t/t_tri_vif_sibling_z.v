// DESCRIPTION: Verilator: Resolve virtual and wired interface drive masks independently
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 Wilson Snyder
// SPDX-License-Identifier: CC0-1.0

interface pins;
  logic [1:0] data;
endinterface

class driver;
  virtual pins vif;
  task drive(bit [1:0] value);
    vif.data = value;
  endtask
  task release_data;
    vif.data = 'z;
  endtask
endclass

module t;
  pins main_bus();
  pins through_bus();
  logic alternate;
  assign through_bus.data = alternate ? 2'b10 : 'z;
  wire [1:0] a = main_bus.data;
  wire [1:0] b = through_bus.data;
  assign (pull0, pull1) a = 2'b11;
  assign (pull0, pull1) b = 2'b01;
  driver d;
  task automatic check(bit [1:0] want_a, want_b);
    #1;
    $display("a=%b b=%b want=%b,%b", a, b, want_a, want_b);
    if (a !== want_a || b !== want_b) $fatal(1, "lost drive");
  endtask
  initial begin
    d = new;
    d.vif = main_bus;
    alternate = 1;
    d.drive(1);
    check(1, 2);
    alternate = 0;
    d.release_data();
    check(3, 1);
    d.drive(0);
    check(0, 1);
    alternate = 1;
    check(0, 2);
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
