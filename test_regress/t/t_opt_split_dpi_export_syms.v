// DESCRIPTION: Verilator: Preserve the symbol table in outlined DPI export tasks
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

package p;
  int bias;

  class accumulator;
    int total;

    virtual function void add(int amount);
      total += amount + bias;
    endfunction
  endclass

  export "DPI-C" task accumulate;
  task automatic accumulate(input int amount, output int result);
    accumulator a = new;
    #1;
    if (amount > 0) begin
      a.add(amount);
      a.add(amount + 1);
      a.add(amount + 2);
    end
    result = a.total;
  endtask
endpackage

module t;
  initial begin
    int result;
    p::bias = 4;
    p::accumulate(2, result);
    if (result != 21) $stop;
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
