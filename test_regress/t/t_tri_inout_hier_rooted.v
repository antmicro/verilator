// DESCRIPTION: Verilator: Verilog Test module
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

module driver(inout wire pin, input bit en, data, output wire sensed);
  assign pin = en ? data : 1'bz;
  assign sensed = pin;
endmodule

module host(input bit [1:0] en, output wire [1:0] local_pins, driven_pins);
  wire high_pin, low_pin;
  pullup (high_pin);
  pulldown (low_pin);
  assign local_pins = {high_pin, low_pin};
  driver a($root.t.right.high_pin, en[1], 1'b0, driven_pins[1]);
  driver b(t.left.low_pin, en[0], 1'b1, driven_pins[0]);
endmodule

module t;
  bit [3:0] en;
  wire [1:0] l, r, dl, dr;
  host left(en[1:0], l, dl);
  host right(en[3:2], r, dr);

  initial begin
    for (int i = 0; i < 16; ++i) begin
      en = 4'(i);
      #1;
      if (l !== {1'b1, en[0] | en[2]} || r !== {~(en[1] | en[3]), 1'b0}
          || dl !== {r[1], l[0]} || dr !== dl)
        $fatal(1, "en=%b local=%b,%b sensed=%b,%b", en, l, r, dl, dr);
    end
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
