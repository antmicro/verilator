// DESCRIPTION: Verilator: Constrain enum fields of unpacked structs and struct arrays
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

typedef enum logic [3:0] {Data = 0, Info = 1, Info1 = 2, Info2 = 4} part_e;
typedef struct {
  rand part_e part;
  rand part_e extra;
  rand bit [7:0] addr;
} op_t;

class tx;
  rand op_t op;
  rand bit bank;
  rand op_t rows[2];
  constraint addr_c {
    solve bank before op.part, op.addr;
    if (op.part != Data) op.addr inside {[0:31]};
    op.part > Info1;
    foreach (rows[i]) {
      rows[i].part > Info1;
      rows[i].addr == i[7:0];
    }
  }
endclass

module t;
  initial begin
    tx x;
    x = new;
    repeat (12) begin
      if (x.randomize() == 0) $fatal(1, "unexpected unsat");
      if (x.op.part != Info2 || x.op.addr > 31) $fatal(1, "invalid field %0d", x.op.part);
      if (!(x.op.extra inside {Data, Info, Info1, Info2})) $fatal(1, "invalid sibling");
      foreach (x.rows[i]) begin
        if (x.rows[i].part != Info2 || x.rows[i].addr != i[7:0]) $fatal(1, "invalid row %0d", i);
        if (!(x.rows[i].extra inside {Data, Info, Info1, Info2})) $fatal(1, "invalid row sibling");
      end
    end
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
