// DESCRIPTION: Verilator: Initialize a lookup with an implicit sensitivity list
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 Antmicro Ltd
// SPDX-License-Identifier: CC0-1.0

module lookup(input logic [1:0] index, output logic [3:0] result);
  /* verilator no_inline_module */
  always @* begin : decode
    logic [3:0] value;
    value = 0;
    case (index)
      2'd0: value = 4'd9;
      2'd1: value = 4'd6;
      2'd2: value = 4'd3;
      2'd3: value = 4'd12;
      default: begin
        $display("Unknown lookup index");
        value = 0;
      end
    endcase
    result = value;
  end
endmodule

module t;
  logic [1:0] index;
  wire [3:0] held, driven;
  lookup fixed_input(2'd0, held);
  lookup changing_input(index, driven);

  initial begin
    #1;
    if (held !== 4'd9) $stop;
    index = 1;
    #1;
    if (driven !== 4'd6) $stop;
    index = 0;
    #1;
    if (driven !== 4'd9 || held !== 4'd9) $stop;
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
