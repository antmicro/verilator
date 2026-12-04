// DESCRIPTION: Verilator: Verilog Test module
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

module check_order #(parameter type key_t = int, parameter bit SIGNED_ORDER = 1) ();
   localparam int W = $bits(key_t);
   localparam key_t LOW = key_t'({1'b1, {(W-1){1'b0}}});
   localparam key_t NEG = key_t'('1);
   localparam key_t ZERO = key_t'(0);
   localparam key_t ONE = key_t'(1);
   localparam key_t HIGH = key_t'({2'b01, {(W-2){1'b0}}});
   int values[key_t];
   initial begin
      key_t ordered[5], key;
      int count;
      if (SIGNED_ORDER) ordered = '{LOW, NEG, ZERO, ONE, HIGH};
      else              ordered = '{ZERO, ONE, HIGH, LOW, NEG};
      values[ONE] = 1;
      values[NEG] = 2;
      values[HIGH] = 3;
      values[LOW] = 4;
      values[ZERO] = 5;
      if (values.num() != 5 || values[LOW] != 4) $fatal(1, "key lookup");
      if (values.first(key) != 1) $fatal(1, "first");
      foreach (ordered[i]) begin
         if (key !== ordered[i]) $fatal(1, "%m forward[%0d]=%h expected %h", i, key, ordered[i]);
         if (values.next(key) != int'(i < 4)) $fatal(1, "next");
      end
      if (values.last(key) != 1) $fatal(1, "last");
      for (int i = 4; i >= 0; --i) begin
         if (key !== ordered[i]) $fatal(1, "%m reverse[%0d]=%h expected %h", i, key, ordered[i]);
         if (values.prev(key) != int'(i > 0)) $fatal(1, "prev");
      end
      foreach (values[k]) begin
         if (k !== ordered[count]) $fatal(1, "%m foreach[%0d]=%h", count, k);
         ++count;
      end
      if (count != 5) $fatal(1, "foreach count");
   end
endmodule

module check_copy #(parameter int Width = 32);
   typedef bit signed [Width-1:0] signed_key_t;
   typedef bit [Width-1:0] unsigned_key_t;
   int signed_values[signed_key_t];
   int unsigned_values[unsigned_key_t];
   initial begin
      signed_key_t sk;
      unsigned_key_t uk;
      unsigned_values = '{default: 17};
      unsigned_values['1] = 4;
      unsigned_values[0] = 5;
      signed_values[1] = 9;
      signed_values = unsigned_values;
      if (signed_values.size() != 2 || signed_values.exists(1)) $fatal(1, "replace");
      if (signed_values.first(sk) != 1 || sk !== -1 || signed_values[sk] != 4) $fatal(1, "signed first");
      if (signed_values[1] != 17 || signed_values[0] != 5) $fatal(1, "copied default and zero");
      signed_values[0] = 8;
      if (unsigned_values[0] != 5) $fatal(1, "independent copy");
      unsigned_values = signed_values;
      if (unsigned_values.first(uk) != 1 || uk != 0 || unsigned_values[uk] != 8) $fatal(1, "unsigned first");
      if (unsigned_values['1] != 4 || unsigned_values[2] != 17) $fatal(1, "unsigned entries");
   end
endmodule

module t;
   check_copy #(32) copy_word();
   check_copy #(69) copy_wide();
   typedef enum bit signed [3:0] {KMIN = -8, KNEG = -1, KZERO = 0, KONE = 1, KHIGH = 4} enum_t;
   check_order #(enum_t) enum_keys();
   check_order #(bit signed [3:0]) packed_keys();
   check_order #(int) int_keys();
   check_order #(bit signed [36:0]) partial_long_keys();
   check_order #(longint) long_keys();
   check_order #(bit signed [68:0]) wide_keys();
   check_order #(bit [3:0], 0) unsigned_keys();
   check_order #(bit [68:0], 0) unsigned_wide_keys();
   initial begin
      #1;
      $display("*-* All Finished *-*");
      $finish;
   end
endmodule
