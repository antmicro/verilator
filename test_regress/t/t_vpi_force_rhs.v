// DESCRIPTION: Verilator: Live procedural forces on public nets
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 Antmicro
// SPDX-License-Identifier: CC0-1.0

module t;
  import "DPI-C" function int check_registration();
  import "DPI-C" context function int force_value(input string path, input int value);
  import "DPI-C" context function int release_value(input string path);
  import "DPI-C" context function int read_value(input string path);
  import "DPI-C" context function int deposit(input string path, input int value);
  bit [7:0] driver = 8'h6a, first = 8'ha5;
  bit [3:0] second = 4'h6;
  wire [7:0] bus /* verilator public_flat_rw */ /* verilator forceable */ = driver;

  import "DPI-C" context function int put_real(input string path, input real value, input int mode);
  import "DPI-C" context function real get_real(input string path);
  typedef enum int {DepositReal, ForceReal, ReleaseReal} real_op_t;
  real ordinary_real = 1.25, live_real = -2.5;
  real real_bus /* verilator public_flat_rw */ /* verilator forceable */;
  assign real_bus = ordinary_real;

  logic [95:0] wide_driver = 96'h0bad_f00d_cafe_beef_c001_d00d;
  logic [95:0] wide_live = 96'hf012_3456_789a_bcde_2468_1357;
  wire [95:0] wide_bus /* verilator public_flat_rw */ /* verilator forceable */ = wide_driver;

  task automatic check_wide(input logic [95:0] expected);
    logic [95:0] readback;
    readback = {read_value("t.wide_bus[95:64]"), read_value("t.wide_bus[63:32]"),
                read_value("t.wide_bus[31:0]")};
    if (wide_bus !== expected || readback !== expected)
      $fatal(1, "Expected %h, got HDL %h, VPI %h", expected, wide_bus, readback);
  endtask

  task automatic check_real(input real expected);
    real readback = get_real("t.real_bus");
    if (real_bus != expected || readback != expected)
      $fatal(1, "Expected %g, got HDL %g, VPI %g", expected, real_bus, readback);
  endtask

  task automatic check(input byte unsigned expected);
    if (bus !== expected || read_value("t.bus") != int'(expected))
      $fatal(1, "Expected %h, got HDL %h, VPI %h", expected, bus, read_value("t.bus"));
  endtask

  initial begin
    automatic int registration = check_registration();
    if (registration != 0) $fatal(1, "force registration check %0d failed", registration);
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
    // A write to the legacy data register leaves HDL and VPI owners intact.
    if (0 == deposit("t.bus__VforceVal", 0)) $stop;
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
    force bus = first;
    #1;
    if (0 == deposit("t.bus__VforceEn[7:4]", 0)) $stop;
    #1;
    check(8'h6f);
    if (0 == deposit("t.bus__VforceVal[7:4]", 'hb)) $stop;
    if (0 == deposit("t.bus__VforceEn[7:4]", 'hf)) $stop;
    #1;
    check(8'hbf);
    first = 8'h3e;
    #1;
    check(8'hbe);
    release bus;
    #1;
    check(8'h6a);

    // Reassign a legacy mask that crosses a word boundary within a live 96-bit force.
    force wide_bus = wide_live;
    #1;
    check_wide(wide_live);
    if (0 == deposit("t.wide_bus__VforceEn[75:55]", 0)) $stop;
    #1;
    check_wide({wide_live[95:76], wide_driver[75:55], wide_live[54:0]});
    if (0 == deposit("t.wide_bus__VforceVal[75:55]", 'h1953a7)) $stop;
    if (0 == deposit("t.wide_bus__VforceEn[75:55]", 'h1fffff)) $stop;
    wide_live = ~wide_live;
    #1;
    check_wide({wide_live[95:76], 21'h1953a7, wide_live[54:0]});
    release wide_bus;
    #1;
    check_wide(wide_driver);

    force real_bus = live_real;
    #1;
    check_real(live_real);
    live_real = -9.25;
    #1;
    check_real(live_real);
    if (0 == put_real("t.real_bus", 4.5, ForceReal)) $stop;
    #1;
    check_real(4.5);
    live_real = -13.75;
    if (0 == put_real("t.real_bus__VforceVal", 0.125, DepositReal)) $stop;
    #1;
    check_real(4.5);
    if (0 == put_real("t.real_bus", 0, ReleaseReal)) $stop;
    #1;
    check_real(ordinary_real);
    $write("*-* All Finished *-*\n");
    $finish;
  end
endmodule
