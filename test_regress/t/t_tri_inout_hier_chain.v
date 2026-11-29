// DESCRIPTION: Verilator: Verilog Test module
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

module pad(output wire sensed);
  wire bus;
  pullup (bus);
  assign sensed = bus;
endmodule

module relay(inout wire pin, output wire sensed);
  assign sensed = pin;
endmodule

module pulled(inout wire pin, output wire sensed);
  pullup (pin);
  assign sensed = pin;
endmodule

module driver(inout wire pin, input bit en);
  assign pin = en ? 1'b0 : 1'bz;
endmodule

module t;
  bit [1:0] en;
  wire [1:0] a, b;
  pad p0(a[0]);
  relay r0(p0.bus, b[0]);
  driver d0(r0.pin, en[0]);

  driver d1(r1.pin, en[1]);
  relay r1(p1.bus, b[1]);
  pad p1(a[1]);

  wire loop_a, loop_b;
  driver dc(first.pin, en[0]);
  pulled first(second.pin, loop_a);
  pulled second(first.pin, loop_b);

  initial begin
    for (int i = 0; i < 4; ++i) begin
      en = 2'(i);
      #1;
      if (a !== ~en || b !== ~en || loop_a !== ~en[0] || loop_b !== loop_a)
        $fatal(1, "en=%b pads=%b relays=%b loop=%b%b", en, a, b, loop_a, loop_b);
    end
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
