// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0
module t;
  bit en, strong_en;
  tri a, b;
  rnmos n(a, 1'b0, en);
  rpmos p(b, 1'b1, !en);
  assign a = strong_en ? 1'b1 : 1'bz;
  assign b = strong_en ? 1'b0 : 1'bz;
  initial begin
    en = 1;
    #1;
    if (a !== 1'b0 || b !== 1'b1) $fatal(1,"resistive rail");
    strong_en = 1;
    #1;
    if (a !== 1'b1 || b !== 1'b0) $fatal(1,"strong driver must win");
    en = 0;
    strong_en = 0;
    #1;
    if (a !== 1'bz || b !== 1'bz) $fatal(1,"switch off");
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
