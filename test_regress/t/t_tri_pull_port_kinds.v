// DESCRIPTION: Verilator: Verilog Test module
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

module pins(output bit b, output logic l, output [1:0] n, output var logic v,
            output int i, output p);
endmodule
module t;
  tri1 b,l,v,p;
  tri1 [1:0] n;
  tri1 [31:0] i;
  pins inst(b,l,n,v,i,p);
  initial begin
    #1;
    // A typed variable drives its own initial value. Only the implicit nets float.
    if (b !== 0 || l === 1'b1 || v === 1'b1 || i === '1 || {p,n} !== '1)
      $fatal(1, "b %b l %b v %b i %x p %b n %b", b, l, v, i, p, n);
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
