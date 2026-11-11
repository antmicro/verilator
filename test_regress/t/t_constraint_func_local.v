// DESCRIPTION: Verilator: Verilog Test module
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0
package pkg;
  function automatic bit [3:0] half(bit [3:0] x);
    bit [3:0] y;
    y = x / 2;
    return y;
  endfunction

  function automatic bit [3:0] calc(bit [3:0] x);
    bit [3:0] a, b;
    a = x + 1;
    b = 2 * a;
    a = 0;
    return b + a;
  endfunction
  function automatic bit [3:0] adjust(bit [3:0] x);
    bit [3:0] y;
    y = x + 1;
    if (y[0]) return y ^ 4'ha;
    return y - 2;
  endfunction
  function automatic bit [3:0] choose(bit [3:0] x);
    bit [3:0] y;
    if (x[0]) y = x + 1;
    else y = x - 1;
    return y ^ 4'h5;
  endfunction
endpackage

class Item;
  rand bit [3:0] x, y, z, adjust, choose;
  bit [3:0] wanted;
  constraint c {x == wanted; y == pkg::half(x); adjust == pkg::adjust(x); choose == pkg::choose(x);}
endclass

module t;
  Item obj;
  initial begin
    obj = new;
    for (int i = 0; i < 16; ++i) begin
      obj.wanted = 4'(i);
      if ((obj.randomize() with {z == pkg::calc(x);}) != 1) $stop;
      if (obj.adjust != pkg::adjust(obj.wanted) || obj.choose != pkg::choose(obj.wanted)) $stop;
      if (obj.x != 4'(i) || obj.y != 4'(i / 2) || obj.z != 4'(2 * (i + 1))) $stop;
    end
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
