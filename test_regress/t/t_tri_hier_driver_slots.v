// DESCRIPTION: Verilator: Resolve concurrent hierarchical drivers at the selected instance
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

module leaf(output wire [3:0] observed);
  tri [3:0] bus;
  assign (weak0, weak1) bus = 4'ha;
  assign observed = bus;
endmodule

module pair(input bit [1:0] en, output wire [3:0] a, b);
  leaf left(a);
  leaf right(b);
  assign (pull0, pull1) left.bus = en[0] ? 4'h3 : 'z;
  assign (pull0, pull1) right.bus = en[1] ? 4'hc : 'z;
endmodule

module t;
  bit [7:0] enables;
  wire [3:0] a, b, c, d;
  pair first(enables[1:0], a, b);
  pair second(enables[3:2], c, d);
  assign first.left.bus = enables[4] ? 4'h6 : 'z;
  assign second.left.bus = enables[5] ? 4'h9 : 'z;
  assign first.left.bus = enables[6] ? 4'h6 : 'z;
  assign second.right.bus = enables[7] ? 4'h5 : 'z;

  initial begin
    logic [3:0] exp_a, exp_b, exp_c, exp_d;
    for (int i = 0; i < 256; ++i) begin
      enables = 8'(i);
      #1;
      exp_a = (enables[4] || enables[6]) ? 4'h6 : enables[0] ? 4'h3 : 4'ha;
      exp_b = enables[1] ? 4'hc : 4'ha;
      exp_c = enables[5] ? 4'h9 : enables[2] ? 4'h3 : 4'ha;
      exp_d = enables[7] ? 4'h5 : enables[3] ? 4'hc : 4'ha;
      if ({a, b, c, d} !== {exp_a, exp_b, exp_c, exp_d})
        $fatal(1, "enables %h expected %h observed %h", enables,
               {exp_a, exp_b, exp_c, exp_d}, {a, b, c, d});
    end
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
