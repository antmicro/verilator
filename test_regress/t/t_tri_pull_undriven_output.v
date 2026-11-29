// DESCRIPTION: Verilator: Verilog Test module
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

// An undriven wire output contributes high impedance to the pulled-up net.
module quad(output wire pin);
endmodule
module flash(inout wire pin, output wire held);
  quad q(pin);
  assign held = !pin;
endmodule
module sparse(output wire [5:0] pins, input bit data);
  assign pins[3:2] = {data, ~data};
endmodule
module forwarded(output wire [5:0] pins, input bit data);
  sparse leaf(pins, data);
endmodule
// The declaration is ascending to check that coverage uses normalized bit positions.
/* verilator lint_off ASCRANGE */
module complete(output wire [0:5] pins, input bit data);
  /* verilator lint_on ASCRANGE */
  assign {pins[0:1], pins[4:5]} = {data, ~data, ~data, data};
  assign pins[2:3] = {data, data};
endmodule
module variable_port(output bit [5:0] pins, input bit data);
  always_comb pins[3:2] = {data, ~data};
endmodule
module t;
  tri1 pin;
  wire held;
  flash f(pin, held);
  bit data;
  tri1 [5:0] pulled_high, hier_pins, driven, var_pins;
  tri0 [5:0] pulled_low;
  wire [5:0] floating;
  sparse a(pulled_high, data);
  forwarded b(pulled_low, data);
  forwarded c(floating, data);
  sparse h(hier_pins, data);
  assign h.pins[5:4] = {~data, data};
  assign h.pins[1:0] = {data, data};
  complete full(driven, data);
  variable_port v(var_pins, data);
  initial begin
    #1;
    if (pin !== 1'b1 || held !== 1'b0) $fatal(1, "idle pull-up: pin=%b held=%b", pin, held);
    for (int i = 0; i < 2; i++) begin
      data = 1'(i);
      #1;
      if (pulled_high !== {2'b11, data, ~data, 2'b11}) $fatal(1, "pullup %b", pulled_high);
      if (pulled_low !== {2'b00, data, ~data, 2'b00}) $fatal(1, "pulldown %b", pulled_low);
      if (floating[5:4] !== 2'bzz || floating[1:0] !== 2'bzz || floating[3:2] !== {data, ~data})
        $fatal(1, "open %b", floating);
      if (hier_pins !== {~data, data, data, ~data, data, data}) $fatal(1, "hier %b", hier_pins);
      if (driven !== {data, ~data, data, data, ~data, data}) $fatal(1, "complete %b", driven);
      if (var_pins !== {2'b00, data, ~data, 2'b00}) $fatal(1, "variable %b", var_pins);
    end
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
