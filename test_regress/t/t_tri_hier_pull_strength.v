// DESCRIPTION: Verilator: Verilog Test module
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

module leaf(inout wire [1:0] pin, output wire [1:0] seen);
  assign seen = pin;
endmodule

module t;
  bit [1:0] en;
  wire [3:0] bus;
  wire [1:0] sel, other;
  leaf a({bus[1], bus[3]}, sel);
  leaf b({bus[0], bus[2]}, other);
  pullup(a.pin[0]);
  pulldown(a.pin[1]);
  assign (weak0, weak1) bus = 4'b0111;
  assign bus[3] = en[0] ? 1'b0 : 1'bz;
  assign bus[1] = en[1] ? 1'b1 : 1'bz;

  wire [3:0] local_bus;
  pullup(local_bus[2]);
  pulldown(local_bus[0]);
  assign (weak0, weak1) local_bus = en[0] ? 4'b0011 : 4'bzzzz;

  wire [5:0] resolved;
  assign (weak0, strong1) resolved = en[0] ? 'z : '0;
  assign (strong0, pull1) resolved = 6'b110001;

  wire high_net, low_net;
  assign (weak0, pull1) high_net = en[0] ? 1'b1 : 1'bz;
  assign (weak0, weak1) high_net = 1'b0;
  assign high_net = en[1] ? 1'b0 : 1'bz;
  assign (pull0, weak1) low_net = en[0] ? 1'bz : 1'b0;
  assign (weak0, weak1) low_net = 1'b1;
  assign low_net = en[1] ? 1'b1 : 1'bz;

  initial begin
    for (int i = 0; i < 4; ++i) begin
      en = 2'(i);
      #1;
      if (resolved !== 6'b110001) $stop;
      if (high_net !== (en[0] && !en[1]) || low_net !== (en[0] || en[1])) $stop;
      if (sel !== {en[1], ~en[0]} || other !== 2'b11 || bus !== {~en[0], 1'b1, en[1], 1'b1})
        $fatal(1, "en=%b bus=%b selected=%b other=%b", en, bus, sel, other);
      if (en[0]) begin
        if (local_bus !== 4'b0110) $fatal(1, "driven=%b", local_bus);
      end else begin
        if (local_bus[2] !== 1'b1 || local_bus[0] !== 1'b0
            || local_bus[3] !== 1'bz || local_bus[1] !== 1'bz) $fatal(1, "released=%b", local_bus);
      end
    end
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
