// DESCRIPTION: Verilator: Verilog Test module
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 Antmicro
// SPDX-License-Identifier: CC0-1.0

class payload;
  rand bit [4:0] words[$];
  bit [4:0] target;

  constraint sum_c { words.sum() == target; }
  function new(bit [4:0] target);
    this.target = target;
    words = '{0, 0, 0};
  endfunction
endclass

class packet;
  rand payload a, b, empty;
  function new;
    a = new(11);
    b = new(23);
    empty = new(0);
    empty.words.delete();
  endfunction
endclass

module t;
  initial begin
    automatic packet p = new;
    repeat (4) begin
      if (p.randomize() == 0) $stop;
      if (p.a.words.sum() != 5'd11 || p.b.words.sum() != 5'd23 || p.empty.words.size() != 0) $stop;
    end
    $write("*-* All Finished *-*\n");
    $finish;
  end
endmodule
