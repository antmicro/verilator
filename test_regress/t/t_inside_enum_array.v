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
  } e_t;
  e_t q[$] = {A, B};
  e_t a[2] = '{A, B};
  bit [7:0] v;
  typedef enum bit signed [2:0] {
    NEG = -1,
    POS = 2
  } signed_e;
  signed_e signed_q[$] = {NEG, POS};
  bit signed [7:0] signed_v;
  bit signed [2:0] narrow_v;
  bit [7:0] unsigned_a[2] = '{8'hff, 8'd2};
  bit signed [82:0] wide_v;
  bit signed [70:0] wide_a[int];
  int calls;
  function automatic bit signed [7:0] sample_signed();
    calls++;
    return signed_v;
  endfunction
  function automatic bit [7:0] sample ();
    calls++;
    return v;
  endfunction
  initial begin
    v = 3;
    if (!(sample () inside {q}) || !(v inside {a}) || calls != 1) $stop;
    v = 11;
    if (sample () inside {q} || v inside {a} || calls != 2) $stop;
    signed_v = -1;
    if (!(signed_v inside {signed_q})) $stop;
    signed_v = 7;
    if (signed_v inside {signed_q}) $stop;
    for (int i = 0; i < 256; ++i) begin
      signed_v = 8'(i);
      calls = 0;
      if ((sample_signed() inside {signed_q}) != (i == 255 || i == 2) || calls != 1) $stop;
      if ((sample_signed() inside {a, [8'd30:8'd32], signed_q})
          != (i == 1 || i == 2 || i == 3 || i == 7 || (i >= 30 && i <= 32))
          || calls != 2) $stop;
      narrow_v = 3'(i);
      // verilator lint_off WIDTHEXPAND
      if ((narrow_v inside {unsigned_a}) != (narrow_v == 3'sd2)) $stop;
      // verilator lint_on WIDTHEXPAND
    end
    wide_a[5] = -71'sd2;
    wide_v = -83'sd2;
    if (!(wide_v inside {wide_a}) || !(-83'sd2 inside {wide_a})) $stop;
    wide_v = (83'sd1 <<< 71) - 2;
    if (wide_v inside {wide_a}) $stop;
    signed_q.delete();
    calls = 0;
    if ((sample_signed() inside {signed_q}) || calls != 1) $stop;
    $write("*-* All Finished *-*\n");
    $finish;
  end
endmodule
