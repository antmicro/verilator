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
module t;
  tri1 pin;
  wire held;
  flash f(pin, held);
  initial begin
    #1;
    if (pin !== 1'b1 || held !== 1'b0) $fatal(1, "idle pull-up: pin=%b held=%b", pin, held);
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
