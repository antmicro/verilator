// DESCRIPTION: Verilator: Restrict implicit hierarchical nets to valid declaration sites and scopes
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

module t;
  // An earlier outer net is already in scope at the assignment inside branch.
`ifdef BAD_OUTER
  initial $display("%b", t.branch.outer_net);
`endif
  // verilator lint_off IMPLICIT
  assign outer_net = 1'b0;
  // verilator lint_on IMPLICIT
  if (1) begin : branch
    // verilator lint_off IMPLICIT
    assign local_net = 1'b1;
    assign outer_net = 1'b0;
    // verilator lint_on IMPLICIT
  end

  // The generate-local signal is visible only through branch. A bare read cannot declare a net.
`ifdef BAD_LOCAL
  initial $display("%b", t.local_net);
`elsif BAD_UNDECLARED
  initial $display("%b", t.never_declared);
`else
  initial $display("%b %b", t.branch.local_net, t.outer_net);
`endif

  // The directive at the continuous assignment prohibits an implicit net there.
  Strict strict ();
  initial $display("%b", strict.blocked);
  // The implicit net is private to the selected iteration and nested block.
  for (genvar i = 0; i < 2; ++i) begin : indexed
    if (i == 0) begin : selected
      // verilator lint_off IMPLICIT
      assign only_here = 1'b1;
      // verilator lint_on IMPLICIT
    end
  end
`ifdef BAD_INDEXED_SCOPE
  initial $display("%b", indexed[1].selected.only_here);
`endif
endmodule

`default_nettype none
module Strict;
`ifndef BAD_NETTYPE
  wire blocked;
`endif
  assign blocked = 1'b1;
endmodule
`default_nettype wire
