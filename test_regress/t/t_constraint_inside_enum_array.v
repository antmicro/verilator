// DESCRIPTION: Verilator: Verilog Test module
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

module t;
  // verilator lint_off WIDTHTRUNC
  typedef enum bit [2:0] {
    A = 1,
    B = 3
  } key_t;
  class packet;
    key_t choices[$] = {A, B};
    typedef enum bit signed [2:0] {Negative = -1, Positive = 2} signed_key_t;
    signed_key_t signed_choices[$] = {Negative, Positive};
    rand bit [7:0] value;
    rand bit signed [7:0] signed_value;
    constraint in_choices {value inside {choices};}
  endclass
  packet p;
  initial begin
    p = new;
    if (!p.randomize() with {value == 3;}) $stop;
    if (p.value != 3) $stop;
    if (p.randomize() with {value == 11;}) $stop;
    // A signed three-bit -1 extends to 7 for unsigned comparison, and -1 for signed.
    p.in_choices.constraint_mode(0);
    if (!p.randomize() with {value == 7; value inside {signed_choices};}) $stop;
    if (p.randomize() with {value == 255; value inside {signed_choices};}) $stop;
    if (!p.randomize() with {signed_value == -1; signed_value inside {signed_choices};}) $stop;
    if (p.randomize() with {signed_value == 7; signed_value inside {signed_choices};}) $stop;
    $write("*-* All Finished *-*\n");
    $finish;
  end
endmodule
