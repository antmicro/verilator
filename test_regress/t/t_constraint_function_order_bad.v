// DESCRIPTION: Verilator: Circular constraint function argument dependencies
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

class Pair;
  rand bit a, b;
  function bit identity(bit x);
    bit copy = x;
    return copy;
  endfunction
  constraint cyc { a == identity(b); b == identity(a); }
endclass

module t;
  initial begin
    automatic Pair pair = new;
    void'(pair.randomize());
    $stop;
  end
endmodule
