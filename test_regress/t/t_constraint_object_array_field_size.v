// DESCRIPTION: Verilator: Constrain a child array size through an array of object handles
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 Wilson Snyder
// SPDX-License-Identifier: CC0-1.0

// verilog_format: off
`define stop $stop
`define checkd(gotv,expv) do if ((gotv) !== (expv)) begin $write("%%Error: %s:%0d:  got=%0d exp=%0d\n", `__FILE__,`__LINE__, (gotv), (expv)); `stop; end while(0);
// verilog_format: on

class Row;
  rand byte values[$:5];
  constraint contents {foreach (values[i]) values[i] == byte'(7 + i);}
endclass

class Batch;
  rand Row rows[];
  int lengths[2];

  // Both the parent sizes and the child's element constraints must hold in one solve.
  constraint sizes {
    rows.size() == 2;
    rows[0].values.size() == lengths[0];
    rows[1].values.size() == lengths[1];
  }

  function new;
    rows = new[2];
    foreach (rows[i]) rows[i] = new;
  endfunction
endclass

class MatrixBatch;
  rand Row rows[5:4][-2:-1];
  int first_size = 2;
  constraint sizes {
    rows[5][-1].values.size() == first_size;
  }
endclass

module t;
  initial begin
    static Batch batch = new;
    int ok;
    batch.lengths = '{2, 4};
    ok = batch.randomize();
    `checkd(ok, 1)
    foreach (batch.rows[i]) begin
      `checkd(batch.rows[i].values.size(), batch.lengths[i])
      foreach (batch.rows[i].values[j]) begin
        `checkd(batch.rows[i].values[j], byte'(7 + j))
      end
    end

    // The same queue cannot have two lengths, and a failed solve preserves its elements.
    batch.rows[1] = batch.rows[0];
    ok = batch.randomize();
    `checkd(ok, 0)
    `checkd(batch.rows[0].values.size(), 2)
    `checkd(batch.rows[0].values[1], 8'd8)

    batch.lengths = '{1, 1};
    batch.rows[0].values.rand_mode(0);
    ok = batch.randomize();
    `checkd(ok, 0)
    `checkd(batch.rows[0].values.size(), 2)
    batch.rows[0].values.rand_mode(1);
    ok = batch.randomize();
    `checkd(ok, 1)
    `checkd(batch.rows[1].values.size(), 1)
    `checkd(batch.rows[1].values[0], 8'd7)
    batch.rows.rand_mode(0);
    batch.lengths = '{2, 2};
    ok = batch.randomize();
    `checkd(ok, 0)
    `checkd(batch.rows[1].values.size(), 1)
    batch.rows.rand_mode(1);
    batch.lengths = '{7,7};
    ok = batch.randomize();
    `checkd(ok,0)
    `checkd(batch.rows[0].values.size(),1)
    batch.lengths = '{3,3};
    ok = batch.randomize() with { rows[1].values.size() == 3; };
    `checkd(ok,1)
    `checkd(batch.rows[0].values.size(),3)
    begin
      automatic MatrixBatch matrix = new;
      matrix.rows[5][-1] = new;
      matrix.rows[4][-2] = new;
      ok = matrix.randomize() with { rows[4][-2].values.size() == 4; };
      `checkd(ok, 1)
      `checkd(matrix.rows[5][-1].values.size(), 2)
      `checkd(matrix.rows[4][-2].values.size(), 4)
      `checkd(matrix.rows[4][-2].values[3], 8'd10)
      matrix.rows[4][-2] = matrix.rows[5][-1];
      ok = matrix.randomize() with { rows[4][-2].values.size() == 4; };
      `checkd(ok, 0)
      `checkd(matrix.rows[5][-1].values.size(), 2)
    end
    $write("*-* All Finished *-*\n");
    $finish;
  end
endmodule
