// DESCRIPTION: Verilator: Partial virtual interface writes preserve the other lanes
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

interface bus_if(inout wire [3:0] pins);
  logic [3:0] data;
  assign pins = data;
endinterface

class driver;
  virtual bus_if vif;

  task float_bus;
    vif.data = 'z;
  endtask

  task drive_lane(bit value);
    vif.data[1] <= value;
  endtask

  task drive_pair(bit [1:0] value);
    vif.data[3:2] <= value;
  endtask

  task release_pair;
    vif.data[3:2] = 2'bz0;
  endtask
endclass

module t;
  wire [3:0] a, b;
  assign (pull0, pull1) a = 4'b1111;
  assign (pull0, pull1) b = 4'b0101;
  bus_if first(a);
  bus_if second(b);
  driver d;

  task automatic check(bit [3:0] want_a, want_b);
    #1;
    if (a !== want_a || b !== want_b)
      $fatal(1, "got %b %b expected %b %b", a, b, want_a, want_b);
  endtask

  initial begin
    d = new;
    d.vif = first;
    d.float_bus();
    d.vif = second;
    d.float_bus();
    check(15, 5);
    d.drive_lane(1);
    check(15, 7);
    d.vif = first;
    d.drive_lane(0);
    d.drive_pair(0);
    check(1, 7);
    d.release_pair();
    check(9, 7);
    d.float_bus();
    check(15, 7);
    d.vif = second;
    d.float_bus();
    check(15, 5);
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
