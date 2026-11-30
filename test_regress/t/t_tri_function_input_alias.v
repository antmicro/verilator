// DESCRIPTION: Verilator: Verilog Test module
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

module leaf(input wire [1:0] data);
  wire [1:0] source, mirror;
  alias source = mirror;
  assign source = data;
endmodule

module t;
  bit [3:0] values;

  function automatic logic [1:0] identity(input logic [1:0] value);
    return value;
  endfunction

  function automatic logic [1:0] pair(input logic lo, input logic hi);
    return {hi, lo};
  endfunction

  function automatic logic [1:0] as_bits(input bit [1:0] value);
    return value;
  endfunction

  leaf left(identity(values[1:0]));
  leaf right(identity(pair(.hi(values[3]), .lo(values[2]))));
  leaf converted(as_bits({1'bz, values[0]}));
  leaf gated(as_bits(values[0] ? values[3:2] : 2'bzz));

  initial begin
    for (int i = 0; i < 16; ++i) begin
      values = 4'(i);
      #1;
      if (left.mirror !== values[1:0]) $stop;
      if (right.mirror !== values[3:2]) $stop;
      if (converted.mirror !== {1'b0, values[0]}) $stop;
      if (gated.mirror !== (values[0] ? values[3:2] : 2'b00)) $stop;
    end
    $write("*-* All Finished *-*\n");
    $finish;
  end
endmodule
