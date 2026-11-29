// DESCRIPTION: Verilator: Verilog Test module
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

module pad(output wire sensed);
  wire pin;
  pullup (pin);
  assign sensed = pin;
endmodule

module endpoint(inout wire pin, input bit en);
  assign pin = en ? 1'b0 : 1'bz;
endmodule

module host(input bit en, output wire sensed);
  if (1) begin : cluster
    pad target(sensed);
    if (1) begin : taps
      endpoint driver(target.pin, en);
    end
  end
endmodule

module t;
  bit [1:0] en;
  wire l, r;
  host left(en[0], l), right(en[1], r);
  initial begin
    for (int i = 0; i < 4; ++i) begin
      en = 2'(i);
      #1;
      if ({r, l} !== ~en) $fatal(1, "en=%b observed=%b%b", en, r, l);
    end
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
