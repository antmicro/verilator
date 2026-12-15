// DESCRIPTION: Verilator: Verilog Test module
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 Antmicro
// SPDX-License-Identifier: CC0-1.0

typedef struct {rand int value;} Entry;
typedef bit [94:0] Key;
localparam Key WIDE = 95'h12345678_9abcdef0_87654321;

class Packet;
  rand Entry aa[byte];
  rand Entry wide[Key];
  rand Entry fixed_a[2];
  rand Entry q[$];
  int target;
  bit impossible;

  constraint c {
    aa[8'd3].value == target;
    wide[WIDE].value == target + 1;
    fixed_a[1].value == target + 2;
    q[0].value == target + 3;
    if (impossible) q[0].value != target + 3;
  }

  function new();
    aa[3] = '{value: 1};
    wide[WIDE] = '{value: 2};
    q = '{'{value: 3}, '{value: 4}};
  endfunction

  function int attempt(bit inline_call);
    if (inline_call) return this.randomize() with {q[0].value >= 0;};
    return randomize();
  endfunction

  task check_refs(ref int a, ref int w, ref int f, ref int head);
    for (int i = 0; i < 4; ++i) begin
      target = 20 + i;
      impossible = 0;
      if (attempt(1'(i)) != 1) $stop;
      if (a != target || w != target + 1 || f != target + 2 || head != target + 3) $stop;
      ++target;
      impossible = 1;
      if (attempt(1'(i)) != 0) $stop;
      if (a != target - 1 || w != target || f != target + 1 || head != target + 2) $stop;
      a = 41;
      w = 42;
      f = 43;
      head = 44;
      if (aa[3].value != 41 || wide[WIDE].value != 42 || fixed_a[1].value != 43 || q[0].value != 44) $stop;
    end
  endtask
endclass

module t;
  initial begin
    Packet p;
    p = new;
    p.check_refs(p.aa[3].value, p.wide[WIDE].value, p.fixed_a[1].value, p.q[0].value);
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
