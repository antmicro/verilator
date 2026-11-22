// DESCRIPTION: Verilator: Check deposits on overlapping parts of separately driven array words
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

module t;
  import "DPI-C" context function int deposit(input string path, input int value);
  bit [95:0] a, b;
  wire [95:0] word[2] /* verilator public_flat_rw */;
  assign word[0] = a ^ b;
  assign word[1] = a | b;
  typedef struct packed { logic [9:0] high; logic [23:0] mid; logic [5:0] low; } field_t;
  typedef struct packed { field_t [1:0] data; logic [15:0] tag; } packet_t;
  wire packet_t packet[2] /* verilator public_flat_rw */;
  assign packet[0] = a ^ b;
  assign packet[1] = a | b;
  packet_t expected, sibling;
  logic [95:0] first, second;
  task automatic check;
    #1;
    if (word[0] !== first || word[1] !== second)
      $fatal(1, "got %h %h, expected %h %h", word[0], word[1], first, second);
    if (packet[0] !== expected || packet[1] !== sibling)
      $fatal(1, "got %h %h, expected %h %h", packet[0], packet[1], expected, sibling);
  endtask
  initial begin
    a = 96'h0a0a_aaaa_1234_5678_fedc_ba98;
    b = 96'h5050_5555_8765_4321_a987_6543;
    first = a ^ b;
    second = a | b;
    expected = first;
    sibling = second;
    check();
    if (0 == deposit("t.word[0][70:49]", 'h256789)) $fatal;
    first[70:49] = 'h256789;
    if (0 == deposit("t.word[0][55:28]", 'hda67421)) $fatal;
    first[55:28] = 'hda67421;
    if (0 == deposit("t.word[1][7:4]", 9)) $fatal;
    second[7:4] = 9;
    if (0 == deposit("t.packet[0].data[1].mid", 'hcafeee)) $fatal;
    expected.data[1].mid = 'hcafeee;
    if (0 == deposit("t.packet[1].tag", 'h2222)) $fatal;
    sibling.tag = 'h2222;
    {a, b} = {b, a};
    check();
    a[91] = !a[91];
    first = a ^ b;
    expected = first;
    if (!b[91]) begin
      second = a | b;
      sibling = second;
    end
    check();
    b = 0;
    first = a;
    second = a;
    expected = first;
    sibling = second;
    check();
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
