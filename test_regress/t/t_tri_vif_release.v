// DESCRIPTION: Verilator: Retain the drive mask of a virtual interface write
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 Wilson Snyder
// SPDX-License-Identifier: CC0-1.0

interface bus_if(inout wire [1:0] pins);
  logic [1:0] data;
  assign pins = data;
endinterface

class driver;
  virtual bus_if vif;

  task drive(bit [1:0] value);
    vif.data = value;
  endtask

  task float_bus;
    vif.data = 'z;
  endtask

  task maybe_drive(bit enable, bit [1:0] value);
    vif.data = enable ? value : 'z;
  endtask

  task partial;
    vif.data = 2'bz0;
  endtask
endclass

module t;
  wire [1:0] a, b;
  assign (pull0, pull1) a = 2'b11;
  assign (pull0, pull1) b = 2'b01;
  bus_if first(a);
  bus_if second(b);
  driver d;

  task automatic check(bit [1:0] want_a, want_b);
    #1;
    if (a !== want_a || b !== want_b)
      $fatal(1, "got %b %b expected %b %b", a, b, want_a, want_b);
  endtask

  initial begin
    d = new;
    d.vif = first;
    d.drive(0);
    d.vif = second;
    d.drive(0);
    check(0, 0);
    d.float_bus();
    check(0, 1);
    d.vif = first;
    d.partial();
    check(2, 1);
    d.float_bus();
    check(3, 1);
    d.drive(0);
    check(0, 1);
    d.vif = second;
    d.drive(2);
    check(0, 2);
    d.maybe_drive(0, 0);
    check(0, 1);
    d.maybe_drive(1, 0);
    check(0, 0);
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
