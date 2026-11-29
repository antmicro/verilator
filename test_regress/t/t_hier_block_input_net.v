// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0
module leaf(output wire q, input bit en);
  assign q = en ? 1'b1 : 1'bz;
endmodule

module block(input wire pin, input bit en);
   /*verilator hier_block*/
   leaf l(pin, en);
endmodule

module t;
   tri net_bit;
   bit en;
   block on_net(net_bit, en);
   initial begin
      #1;
      if (net_bit !== 1'bz) $fatal;
      en = 1;
      #1;
      if (net_bit !== 1) $fatal;
      en = 0;
      #1;
      if (net_bit !== 1'bz) $fatal;
      $display("*-* All Finished *-*");
      $finish;
   end
endmodule
