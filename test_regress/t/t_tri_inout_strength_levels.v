// DESCRIPTION: Verilator: Verilog Test module
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

module driver(inout wire pin, input bit [1:0] en, output wire seen);
  assign (weak0, weak1) pin = en[0] ? 1'b0 : 1'bz;
  assign pin = en[1] ? 1'b0 : 1'bz;
  assign seen = pin;
endmodule

module relay(inout wire pin, input bit [1:0] en, output wire seen);
  driver d(pin, en, seen);
endmodule

module weak_output(output wire pin, input bit en);
  assign (weak0, weak1) pin = en ? 1'b1 : 1'bz;
endmodule

module variable_output(output logic pin, input bit en);
  always_comb pin = en ? 1'b1 : 1'bz;
endmodule

module t;
  bit [3:0] enables;
  wire left, right, left_seen, right_seen;
  relay l(left, enables[1:0], left_seen);
  relay r(right, enables[3:2], right_seen);
  assign (pull0, pull1) left = 1'b1;
  assign (pull0, pull1) right = 1'b1;

  wire net_bus, variable_bus;
  weak_output wn(net_bus, enables[0]);
  variable_output vv(variable_bus, enables[0]);
  assign (pull0, pull1) net_bus = 1'b0;
  assign (pull0, pull1) variable_bus = 1'b0;

  initial begin
    for (int i = 0; i < 16; ++i) begin
      enables = 4'(i);
      #1;
      if (net_bus !== 1'b0 || variable_bus !== enables[0])
        $fatal(1, "output net=%b variable=%b", net_bus, variable_bus);
      if ({left, left_seen} !== {2{~enables[1]}}
          || {right, right_seen} !== {2{~enables[3]}})
        $fatal(1, "enables=%b left=%b/%b right=%b/%b", enables, left, left_seen, right, right_seen);
    end
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
