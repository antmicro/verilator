// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0
module leaf(output wire q, input bit en);
  assign q = en ? 1'b1 : 1'bz;
endmodule

module block(input wire [1:0] bus, input bit en, output wire sample);
  /*verilator hier_block*/
  leaf l(bus[0], en);
  assign sample = bus[1];
endmodule

module t;
  tri net_bit;
  bit en, external_bit;
  wire sample, expr_sample;
  wire external_wire = external_bit;
  block on_net({external_wire, net_bit}, en, sample);
  block on_expr({external_bit, 1'b0} ^ 2'b10, en, expr_sample);
  initial begin
    #1;
    if (net_bit !== 1'bz || sample !== 0 || expr_sample !== 1) $fatal;
    external_bit = 1;
    en = 1;
    #1;
    if (net_bit !== 1 || sample !== 1 || expr_sample !== 0) $fatal;
    en = 0;
    #1;
    if (net_bit !== 1'bz) $fatal;
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
