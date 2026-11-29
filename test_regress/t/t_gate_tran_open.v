// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0
module pad(inout wire a,b, input bit en, output wire seen);
  tran (a,b);
  assign b = en ? 1'b1 : 1'bz;
  assign seen = a;
endmodule
module t;
  bit internal_en, external_en;
  tri left, right;
  wire left_seen, right_seen, isolated_seen;
  assign left = external_en ? 1'b0 : 1'bz;
  assign right = external_en ? 1'b0 : 1'bz;
  pad p(.a(left), .b(), .en(internal_en), .seen(left_seen));
  pad q(.a(), .b(right), .en(internal_en), .seen(right_seen));
  pad isolated(.a(), .b(), .en(1'b1), .seen(isolated_seen));
  initial begin
    external_en = 1;
    #1;
    if (left_seen !== 0 || right_seen !== 0 || isolated_seen !== 1) $fatal;
    external_en = 0; internal_en = 1;
    #1;
    if (left !== 1 || right !== 1 || left_seen !== 1 || right_seen !== 1) $fatal;
    internal_en = 0;
    #1;
    if (left !== 1'bz || right !== 1'bz || isolated_seen !== 1) $fatal;
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
