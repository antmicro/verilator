// DESCRIPTION: Equivalent typed bind-list targets share their hierarchical leaf model.
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

module mark (output wire hit);
  assign hit = 1'b1;
endmodule

module leaf (output wire [1:0] seen);
  /*verilator hier_block*/
  wire picked, side;
  assign seen = {picked === 1'b1, side === 1'b1};
endmodule

module bank (output wire [3:0] seen);
  /*verilator hier_block*/
  leaf left (seen[3:2]);
  leaf right (seen[1:0]);
endmodule

module t;
  wire [3:0] first, second;
  bank a (first);
  bank b (second);

  bind leaf : t.a.right, t.b.left mark chosen (.hit(picked));
  bind leaf : t.a.left mark side_only (.hit(side));

  initial begin
    #1;
    if ({first, second} !== 8'b01101000) $fatal(1, "Unexpected bind selection %b %b", first, second);
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
