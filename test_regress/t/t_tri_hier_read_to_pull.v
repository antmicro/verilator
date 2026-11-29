// DESCRIPTION: Verilator: Verilog Test module
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

module leaf(input bit enable
`ifdef EXPORT_PIN
      , output wire pin
`endif
);
`ifndef EXPORT_PIN
  wire pin;
`endif
`ifndef EXTERNAL_DRIVER
  assign pin = enable ? 1'b0 : 1'bz;
`endif
endmodule

module t;
  bit enable;
  tri1 observed;
`ifdef EXPORT_PIN
  leaf dut(.enable(enable), .pin(observed));
`else
  leaf dut(.enable(enable));
`ifdef EXTERNAL_DRIVER
  assign dut.pin = enable ? 1'b0 : 1'bz;
`endif
  assign observed = dut.pin;
`endif
  initial begin
    #1;
    if (observed !== 1'b1) $fatal(1, "idle pull-up: %b", observed);
    enable = 1;
    #1;
    if (observed !== 1'b0) $fatal(1, "active drive: %b", observed);
    enable = 0;
    #1;
    if (observed !== 1'b1) $fatal(1, "release: %b", observed);
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
