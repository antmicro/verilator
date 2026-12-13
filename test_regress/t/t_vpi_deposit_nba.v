// DESCRIPTION: Verilator: Preserve VPI deposits on bits without a pending NBA
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 Wilson Snyder
// SPDX-License-Identifier: CC0-1.0

module dut (
    input logic clk,
    input logic rst_n,
    input logic [1:0] mode,
    output logic [8:0] q /*verilator public_flat_rw*/
);
  always_ff @(posedge clk or negedge rst_n) begin
    if (!rst_n) q <= 9'h0fa;
    else if (mode == 1) q <= 9'h123;
    else if (mode == 2) q[3:0] <= 4'h5;
  end
endmodule

module t;
  import "DPI-C" context function int deposit(input string path, input int value);
  import "DPI-C" context function int read_value(input string path);
  logic clk, rst_n;
  logic [1:0] mode;
  logic [8:0] q;
  dut u_dut (.*);

  task automatic check_deposit(input logic [1:0] write_mode, input int value,
                               input logic [8:0] expected);
    mode = write_mode;
    #1 clk = 1;
    // Inactive region, after the clocked process and before NBA commit.
    #0;
    if (0 == deposit("t.u_dut.q", value)) $stop;
    if (read_value("t.u_dut.q") != value) $stop;
    #1 clk = 0;
    if (q !== expected) $fatal(1, "mode=%d got %h expected %h", mode, q, expected);
  endtask

  initial begin
    clk = 0;
    rst_n = 0;
    mode = 0;
    #1 clk = 1;
    #1 clk = 0;
    rst_n = 1;
    if (q !== 9'h0fa) $stop;
    check_deposit(0, 'h06a, 9'h06a);
    check_deposit(1, 'h055, 9'h123);
    check_deposit(2, 'h1bc, 9'h1b5);
    check_deposit(0, 'h088, 9'h088);
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
