// DESCRIPTION: Verilator: Verilog Test module
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 Antmicro
// SPDX-License-Identifier: CC0-1.0

module t;
  wire wide_done, register_done;
  wide_case wide_test(wide_done);
  register_case reg_test(register_done);
  initial begin
    wait (wide_done && register_done);
    $write("*-* All Finished *-*\n");
    $finish;
  end
endmodule

module wide_case(output bit done);
  import "DPI-C" context function int force_value(input string path, input int value);
  import "DPI-C" context function int release_value(input string path);
  import "DPI-C" context function int read_value(input string path);
  import "DPI-C" context function int deposit(input string path, input int value);
  localparam logic [95:0] base = 96'h0bad_f00d_cafe_beef_c001_d00d;
  localparam logic [95:0] sibling = 96'hdead_beef_f00d_fade_1234_5678;
  bit [95:0] live = 96'hf012_3456_789a_bcde_2468_1357;
  wire [95:0] words[3:2][5:6] /* verilator public_flat_rw */ /* verilator forceable */;
  assign words[3][6] = base;
  assign words[2][5] = sibling;
  wire [95:0] observed = words[3][6] ^ sibling;
  task automatic check(input int step, input logic [95:0] expected);
    logic [95:0] via_vpi;
    via_vpi = {read_value("t.wide_test.words[3][6][95:64]"), read_value("t.wide_test.words[3][6][63:32]"),
               read_value("t.wide_test.words[3][6][31:0]")};
    if (words[3][6] !== expected || observed !== (expected ^ sibling) || via_vpi !== expected
        || words[2][5] !== sibling || read_value("t.wide_test.words[2][5][31:0]") !== sibling[31:0])
      $fatal(1,"step %0d HDL=%h dependent=%h VPI=%h expected=%h",step,words[3][6],observed,via_vpi,expected);
    $display("step=%0d HDL=VPI=%h",step,expected);
  endtask
  logic [95:0] expected;
  initial begin
    #1; check(0,base);
    force words[3][6] = live;
    #1; check(1,live);
    if (0 == force_value("t.wide_test.words[3][6][74:55]",'h5ac13)) $fatal;
    expected = live;
    expected[74:55] = 20'h5ac13;
    if (read_value("t.wide_test.words[3][6][74:55]") != 'h5ac13) $fatal(1,"immediate force read");
    #1; check(2,expected);
    if (0 == deposit("t.wide_test.words__VforceVal[3][6][74:55]",0)) $fatal;
    #1; check(7,expected);
    live = ~live;
    expected = live;
    expected[74:55] = 20'h5ac13;
    #1; check(3,expected);
    if (0 == release_value("t.wide_test.words[3][6][68:61]")) $fatal;
    expected[68:61] = base[68:61];
    if (read_value("t.wide_test.words[3][6][68:61]") != int'(base[68:61])) $fatal(1,"immediate release read");
    #1; check(4,expected);
    if (0 == release_value("t.wide_test.words[3][6][74:55]")) $fatal;
    live = live ^ 96'hff33_6699_a5a5_1234_4321_7654;
    expected = live;
    expected[74:55] = base[74:55];
    #1; check(5,expected);
    release words[3][6];
    #1; check(6,base);
    force words[3][6] = live;
    #1; check(8,live);
    if (0 == deposit("t.wide_test.words__VforceVal[2][5][7:0]",'h87)) $fatal;
    if (0 == deposit("t.wide_test.words__VforceEn[2][5][7:0]",'hff)) $fatal;
    #1;
    if (words[2][5][7:0] !== 8'h87 || words[3][6] !== live) $stop;
    if (0 == deposit("t.wide_test.words__VforceEn[2][5][7:0]",0)) $fatal;
    #1; check(8,live);
    if (0 == deposit("t.wide_test.words__VforceVal[3][6][75:55]",'h1953a7)) $fatal;
    if (0 == deposit("t.wide_test.words__VforceEn[3][6][75:55]",'h1fffff)) $fatal;
    expected = live;
    expected[75:55] = 21'h1953a7;
    #1; check(9,expected);
    if (0 == deposit("t.wide_test.words__VforceEn[3][6][69:63]",0)) $fatal;
    live = ~live;
    expected = live;
    expected[75:55] = 21'h1953a7;
    expected[69:63] = base[69:63];
    #1; check(10,expected);
    if (0 == deposit("t.wide_test.words__VforceEn[3][6][75:55]",0)) $fatal;
    live = live ^ 96'h5555_aaaa_5555_aaaa_5555_aaaa;
    expected = live;
    expected[75:55] = base[75:55];
    #1; check(11,expected);
    release words[3][6];
    #1; check(12,base);
    done = 1;
  end
endmodule

module register_case(output bit done);
  import "DPI-C" context function int force_value(input string path, input int value);
  import "DPI-C" context function int release_value(input string path);
  import "DPI-C" context function int deposit(input string path, input int value);
  import "DPI-C" context function int read_value(input string path);
  logic [15:0] regs[-1:1] /* verilator public_flat_rw */ /* verilator forceable */;
  task automatic check(input int step, input logic [15:0] expected);
    int val;
    val = read_value("t.reg_test.regs[0]");
    if (regs[0] !== expected || val != int'(expected) || regs[-1] !== 16'h714c)
      $fatal(1,"step %0d HDL=%h VPI=%h expected=%h sibling=%h",step,regs[0],val,expected,regs[-1]);
    $display("step=%0d HDL=VPI=%h",step,expected);
  endtask
  initial begin
    regs[-1] = 'h714c;
    regs[0] = 'h1234;
    #1; check(0,16'h1234);
    if (0 == force_value("t.reg_test.regs[0][11:4]",'h5a)) $fatal;
    #1; check(1,16'h15a4);
    if (0 == force_value("t.reg_test.regs[0][7:2]",'h12)) $fatal;
    #1; check(2,16'h1548);
    if (0 == deposit("t.reg_test.regs[0]",'hc3d7)) $fatal;
    if (read_value("t.reg_test.regs[0]") != 'hc54b) $fatal(1,"immediate masked deposit");
    #1; check(3,16'hc54b);
    if (0 == release_value("t.reg_test.regs[0][7:2]")) $fatal;
    #1; check(4,16'hc54b);
    regs[0] = 'h1111;
    #1; check(5,16'h1511);
    if (0 == release_value("t.reg_test.regs[0][11:8]")) $fatal;
    #1; check(6,16'h1511);
    regs[0] = 'h0060;
    #1; check(7,16'h0060);
    done = 1;
  end
endmodule
