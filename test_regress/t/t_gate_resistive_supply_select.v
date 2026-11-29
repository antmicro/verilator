// DESCRIPTION: Resistive MOS data selected from local and hierarchical supply nets
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

module rails;
  supply0 [1:0][3:0] zeros;
  supply1 [7:4] ones;
endmodule

module t;
  rails child();
`ifdef NONSUPPLY
  wire [3:0] zeros;
  assign (weak1, weak0) zeros = '0;
`else
  supply0 [3:0] zeros;
`endif
  supply1 [3:0] ones;
  bit gate, opposing, hard;
  bit [1:0] index;
  wire [3:0] observed;
  rnmos n(observed[0], zeros[index], gate);
  rpmos p(observed[1], ones[2], !gate);
  rnmos n_child(observed[2], child.zeros[1][index], gate);
  rpmos p_child(observed[3], child.ones[5], !gate);
  assign (weak1, weak0) observed = opposing ? 4'b0101 : 'z;
  assign observed = hard ? 4'b0101 : 'z;
  initial begin
    gate = 1;
    opposing = 1;
    for (int i = 0; i != 4; ++i) begin
      index = 2'(i);
      #1;
      if (observed !== 4'b1010) $fatal(1, "selected supply %d %b", i, observed);
    end
    hard = 1;
    #1;
    if (observed !== 4'b0101) $fatal(1, "strong competition %b", observed);
    gate = 0;
    hard = 0;
    #1;
    if (observed !== 4'b0101) $fatal(1, "weak competition %b", observed);
    opposing = 0;
    #1;
    if (observed !== 4'bzzzz) $fatal(1, "floating %b", observed);
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
