// DESCRIPTION: Drive masks on selected inputs across nested receivers
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0
module receiver(input wire pin, output wire floating);
  assign floating = pin === 1'bz;
endmodule
module receiver_pair(input wire a, b, output wire [1:0] floating);
  receiver lo(a,floating[0]), hi(b,floating[1]);
endmodule
module chip(input wire [1:0] pads, output wire [1:0] floating);
  receiver_pair core(pads[0],pads[1],floating);
endmodule
module t;
  tri [1:0] pads;
  bit [1:0] drive;
  wire [1:0] floating;
  assign pads[0] = drive[0] ? 1'b0 : 1'bz;
  assign pads[1] = drive[1] ? 1'b1 : 1'bz;
  chip dut(pads,floating);
  initial begin
    #1; if (floating !== 2'b11) $fatal;
    drive=1; #1; if (floating !== 2'b10) $fatal;
    drive=2; #1; if (floating !== 2'b01) $fatal;
    drive=3; #1; if (floating !== 0) $fatal;
    drive=0; #1; if (floating !== 3) $fatal;
    $display("*-* All Finished *-*"); $finish;
  end
endmodule
