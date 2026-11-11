// DESCRIPTION: Verilator: A caller-owned array with a random index in an inline constraint
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

class Pick;
  rand int row, value;
endclass

class Caller;
  rand int matrix[][];
  rand int values[];

  function void check();
    Pick p = new;
    int ok;
    matrix = '{'{11, 12}, '{21, 22}};
    values = '{12, 22};
    ok = p.randomize() with {
      row inside {[0:1]};
`ifdef MATRIX
      value == matrix[row][1];
`else
      value == values[row];
`endif
      value == 22;
    };
    if (ok != 1 || p.row != 1 || p.value != 22) $stop;
    ok = p.randomize() with {row == 0; value == values[row]; value == 22;};
    if (ok != 0 || values != '{12, 22}) $stop;
  endfunction
endclass

module t;
  initial begin
    automatic Caller c = new;
    c.check();
    $write("*-* All Finished *-*\n");
    $finish;
  end
endmodule
