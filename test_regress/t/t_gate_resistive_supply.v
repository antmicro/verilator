// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0
module rails;
  supply0 lo;
  supply1 hi;
endmodule

module t;
  rails child();
  bit en, strong_en;
  tri a, b, child_a, child_b;
`ifdef NONSUPPLY
  wire gnd;
  assign (weak0, weak1) gnd = 1'b0;
`else
  supply0 gnd;
`endif
  supply1 vdd;
  rnmos n(a, gnd, en);
  rpmos p(b, vdd, !en);
  rnmos n_child(child_a, child.lo, en);
  rpmos p_child(child_b, child.hi, !en);
  assign child_a = strong_en ? 1'b1 : 1'bz;
  assign child_b = strong_en ? 1'b0 : 1'bz;
  assign a = strong_en ? 1'b1 : 1'bz;
  assign b = strong_en ? 1'b0 : 1'bz;
  initial begin
    en = 1;
    #1;
    if (a !== 1'b0 || b !== 1'b1 || child_a !== 1'b0 || child_b !== 1'b1) $fatal(1,"resistive rail");
    strong_en = 1;
    #1;
    if (a !== 1'b1 || b !== 1'b0 || child_a !== 1'b1 || child_b !== 1'b0) $fatal(1,"strong driver must win");
    en = 0;
    strong_en = 0;
    #1;
    if (a !== 1'bz || b !== 1'bz || child_a !== 1'bz || child_b !== 1'bz) $fatal(1,"switch off");
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
