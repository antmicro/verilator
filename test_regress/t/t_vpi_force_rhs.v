// DESCRIPTION: Verilator: Live procedural forces on public nets
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 Antmicro
// SPDX-License-Identifier: CC0-1.0

module t;
  import "DPI-C" context function int force_value(input string path, input int value);
  import "DPI-C" context function int release_value(input string path);
  import "DPI-C" context function int read_value(input string path);
  bit [7:0] driver = 8'h6a, first = 8'ha5;
  bit [3:0] second = 4'h6;
  wire [7:0] bus /* verilator public_flat_rw */ /* verilator forceable */ = driver;

  task automatic check(input byte unsigned expected);
    if (bus !== expected || read_value("t.bus") != int'(expected))
      $fatal(1, "Expected %h, got HDL %h, VPI %h", expected, bus, read_value("t.bus"));
  endtask

  initial begin
    #1;
    force bus = first;
    #1;
    check(8'ha5);
    first = 8'h39;
    #1;
    check(8'h39);
    force bus[5:2] = second;
    #1;
    check(8'h19);
    first = 8'hc0;
    second = 4'h9;
    #1;
    check(8'he4);
    if (0 == force_value("t.bus[3:2]", 3)) $stop;
    first = 8'h41;
    second = 4'h2;
    #1;
    check(8'h4d);
    if (0 == release_value("t.bus[3:2]")) $stop;
    second = 4'hc;
    #1;
    check(8'h79);
    release bus;
    #1;
    check(8'h6a);
    first = 8'hff;
    second = 4'h0;
    #1;
    check(8'h6a);
    $write("*-* All Finished *-*\n");
    $finish;
  end
endmodule
