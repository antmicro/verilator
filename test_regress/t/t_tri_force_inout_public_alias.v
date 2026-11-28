// DESCRIPTION: Verilator: Verilog Test module
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 Antmicro
// SPDX-License-Identifier: CC0-1.0

module endpoint(inout wire [3:0] pin /*verilator public_flat_rw*/,
                input bit push, drop, input bit [3:0] value);
  always @(posedge push) force pin = value;
  always @(posedge drop) release pin;
endmodule

module vpi_endpoint(inout wire [3:0] pin /*verilator public_flat_rw*/ /*verilator forceable*/);
endmodule

module t;
  typedef enum int {Read, Deposit, Force, Release} access_t;
  import "DPI-C" context function int access_net(string name, access_t mode, int value);

  tri [3:0] bus /*verilator public_flat_rw*/;
  bit [3:0] driver = 5;
  assign bus = driver;
  bit push_l, push_r, drop_l, drop_r;
  bit [3:0] value_l, value_r;
  endpoint left(bus, push_l, drop_l, value_l);
  endpoint right(bus, push_r, drop_r, value_r);

  wire [3:0] spare = 4'd3;
  endpoint other(spare, 1'b0, 1'b0, 4'd0);

  bit [3:0] private_driver = 5;
  wire [3:0] private_bus = private_driver;
  vpi_endpoint vpi_left(private_bus), vpi_right(private_bus);

  task automatic check(input int rootval, leftval, rightval);
    if (int'(bus) != rootval || int'(left.pin) != leftval || int'(right.pin) != rightval)
      $fatal(1, "HDL expected %d/%d/%d, got %d/%d/%d", rootval, leftval, rightval,
             bus, left.pin, right.pin);
    if (access_net("t.bus", Read, 0) != rootval || access_net("t.left.pin", Read, 0) != leftval
        || access_net("t.right.pin", Read, 0) != rightval)
      $fatal(1, "VPI expected %d/%d/%d", rootval, leftval, rightval);
    if (spare != 3 || other.pin != 3 || access_net("t.other.pin", Read, 0) != 3)
      $fatal(1, "unrelated instance changed");
  endtask

  initial begin
    #1; check(5, 5, 5);
    void'(access_net("t.right.pin", Deposit, 9));
    #1; check(5, 5, 9);
    void'(access_net("t.bus", Deposit, 6));
    #1; check(6, 6, 6);
    value_l = 8;
    push_l = 1;
    #1; check(8, 8, 8);
    drop_r = 1;
    #1; check(6, 6, 6);
    void'(access_net("t.left.pin", Deposit, 7));
    #1; check(6, 7, 6);
    value_r = 4;
    push_r = 1;
    #1; check(4, 4, 4);
    drop_l = 1;
    #1; check(6, 6, 6);
    void'(access_net("t.left.pin", Force, 10));
    #1; check(10, 10, 10);
    void'(access_net("t.right.pin", Deposit, 15));
    #1; check(10, 10, 10);
    void'(access_net("t.right.pin", Release, 0));
    #1; check(6, 6, 6);
    void'(access_net("t.right.pin", Force, 11));
    #1; check(11, 11, 11);
    void'(access_net("t.left.pin", Release, 0));
    #1; check(6, 6, 6);
    push_l = 0;
    drop_l = 0;
    #1; push_l = 1;
    #1; check(8, 8, 8);
    void'(access_net("t.right.pin", Release, 0));
    #1; check(6, 6, 6);
    void'(access_net("t.right.pin", Force, 13));
    #1; check(13, 13, 13);
    driver = 2;
    #1; check(13, 13, 13);
    drop_l = 1;
    #1; check(2, 2, 2);
    // These two ports have no HDL force and the backing net is private.
    void'(access_net("t.vpi_left.pin", Force, 10));
    #1;
    if (private_bus != 10 || access_net("t.vpi_right.pin", Read, 0) != 10) $stop;
    private_driver = 7;
    #1;
    void'(access_net("t.vpi_right.pin", Release, 0));
    #1;
    if (private_bus != 7 || access_net("t.vpi_left.pin", Read, 0) != 7) $stop;
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
