// DESCRIPTION: Verilator: Resolve indexed hierarchical names in their selected scope
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

module t;
  wire outer_net = 1'b1;
`ifdef BEFORE
  initial $display("%b", lane[0].outer_net);
`endif
  for (genvar i = 0; i < 2; ++i) begin : lane
    wire member = i[0];
    if (1) begin : nested
      wire value = !member;
    end
  end
  if (1) begin : sibling
    wire outer_net = 1'b0;
  end
`ifdef AFTER
  initial $display("%b", lane[0].outer_net);
`endif

  if (1) begin : selected
    wire outer_net = 1'b0;
    if (1) begin : nested
      wire outer_net = 1'b1;
    end
`ifdef SELECTED
    initial $display("%b", lane[1].outer_net);
`elsif NESTED
    initial $display("%b", lane[1].nested.outer_net);
`endif
  end
`ifdef UNSELECTED
  if (0) begin : unselected
    initial $display("%b", lane[0].outer_net);
  end
`endif

  initial begin
    #1;
    if ({outer_net, sibling.outer_net, selected.outer_net} !== 3'b100) $stop;
    if ({lane[0].member, lane[1].member} !== 2'b01) $stop;
    if ({lane[0].nested.value, lane[1].nested.value} !== 2'b10) $stop;
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
