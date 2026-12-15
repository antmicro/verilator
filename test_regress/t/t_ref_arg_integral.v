// DESCRIPTION: Verilator: Verilog Test module
//
// This file ONLY is placed under the Creative Commons Public Domain, for
// any use, without warranty, 2026 by Verilator Authors.
// SPDX-FileCopyrightText: 2026 Wilson Snyder
// SPDX-License-Identifier: CC0-1.0

module t;
  typedef bit [31:0] word_t;
  typedef struct packed {bit [15:0] hi, lo;} pair_t;

  task automatic check_size(const ref byte values[$], int unsigned size);
    if (values.size() != size) $stop;
  endtask

  task automatic update(ref int unsigned value);
    value = value + 1;
  endtask

  task automatic put(ref pair_t pair);
    pair.hi = 16'h1234;
    pair.lo = 16'h5678;
  endtask

  task automatic set_signed(ref bit signed [7:0] value);
    value = -8'sd2;
  endtask

  initial begin
    byte values[$];
    word_t word_arg;
    bit [3:0][7:0] lanes;
    byte signed_arg;
    values.push_back(1);
    word_arg = 1;
    check_size(values, word_arg);
    update(word_arg);
    if (word_arg != 2) $stop;
    put(word_arg);
    if (word_arg != 32'h12345678) $stop;
    lanes = 32'h4321;
    update(lanes);
    if (lanes != 32'h4322) $stop;
    set_signed(signed_arg);
    if (signed_arg != -2) $stop;
    $write("*-* All Finished *-*\n");
    $finish;
  end
endmodule
