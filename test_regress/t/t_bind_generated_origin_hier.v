// DESCRIPTION: Preserve selected generated binds across hierarchical blocks.
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

module mark(output wire hit);
  assign hit = 1'b1;
endmodule
module leaf(output wire [1:0] seen);
  /*verilator hier_block*/
  wire global_hit, one_hit;
  assign seen = {global_hit === 1'b1, one_hit === 1'b1};
endmodule
module bank(output wire [3:0] seen);
  /*verilator hier_block*/
  leaf left(seen[3:2]);
  leaf right(seen[1:0]);
endmodule
module policy #(parameter bit Enabled = 1);
  if (Enabled) begin : active
    bind leaf mark all_leaves(.hit(global_hit));
    bind t.u.left mark one_leaf(.hit(one_hit));
  end
  if (Enabled && !Enabled) begin : inactive
    bind t.u.right mark unwanted(.hit(one_hit));
  end
endmodule
module t;
  wire [3:0] seen;
  bank u(seen);
  policy #(0) disabled();
  policy #(1) enabled();
  initial begin
    #1;
    if (seen !== 4'b1110) $fatal(1, "selected and global binds, seen=%b", seen);
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
