// DESCRIPTION: Verilator: Verilog Test module
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

class item;
  rand bit value;
  constraint rule { value == 1; }
endclass

class pool;
  item rows[int][];

  function void check();
    item first = new;
    item second = new;
    int bank = 7;
    int i = 1;
    rows[bank] = new[2];
    rows[bank][0] = first;
    rows[bank][1] = second;

    rows[bank][i].rule.constraint_mode(0);
    if (rows[bank][0].rule.constraint_mode() != 1) $fatal(1, "changed sibling");
    if (rows[bank][i].rule.constraint_mode() != 0) $fatal(1, "getter on indexed object");
    if (second.rule.constraint_mode() != 0) $fatal(1, "wrong receiver");
    second.rule.constraint_mode(1);
    if (rows[bank][i].rule.constraint_mode() != 1) $fatal(1, "mode not restored");
  endfunction
endclass

module t;
  initial begin
    pool p;
    p = new;
    p.check();
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
