// DESCRIPTION: Verilator: Reject non-size methods and user-defined size methods in solve-before
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 Verilator contributors
// SPDX-License-Identifier: CC0-1.0

class C;
  function int size();
    return 2;
  endfunction
endclass

class Constraints;
  C nested = new;
  rand int values[];
  rand int choice;
  constraint order_c {
`ifdef USER_SIZE_METHOD
    solve nested.size() before choice;
`else
    solve values.sum() before choice;
`endif
  }
endclass
module t;
  initial begin
    automatic Constraints c = new;
    if (c.randomize() != 1) $stop;
    $finish;
  end
endmodule
