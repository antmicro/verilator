// DESCRIPTION: Verilator: Guarded soft constraints with function solve ordering
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

class Packet;
  rand bit [3:0] x, y;
  bit choose;

  function automatic bit [3:0] transform(bit [3:0] arg);
    return arg + 1;
  endfunction

  constraint c {
    if (choose) soft x == 3;
    else soft x == 7;
    y == transform(x);
  }
endclass

module t;
  initial begin
    automatic Packet p = new;
    repeat (12) begin
      p.choose = !p.choose;
      if (p.randomize() != 1 || p.x != (p.choose ? 3 : 7) || p.y != p.transform(p.x)) $stop;
    end
    $write("*-* All Finished *-*\n");
    $finish;
  end
endmodule
