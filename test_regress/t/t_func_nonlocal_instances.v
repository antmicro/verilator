// DESCRIPTION: Verilator: Schedule nonlocal accesses to outlined SystemVerilog functions
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

module leaf(input int x, output int result);
  int bank[-1:1];
  function automatic int sample(input int v);
    // verilator no_inline_task
    bank[-1] = v + bank[1];
    return bank[-1];
  endfunction
  always @(x) bank[1] = x;
  always_comb result = sample(4);
endmodule

module t;
  int x, y, a, b;
  leaf left(x, a);
  leaf right(y, b);
  initial begin
    for (int i = 0; i < 8; ++i) begin
      x = 5 * i + 2;
      y = 31 - i;
      #1;
      if (a != x + 4 || b != y + 4) $fatal(1, "observed %0d, %0d", a, b);
    end
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
