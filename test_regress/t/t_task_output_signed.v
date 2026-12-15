// DESCRIPTION: Verilator: Verilog Test module
//
// This file ONLY is placed under the Creative Commons Public Domain, for
// any use, without warranty, 2026 by Verilator Authors.
// SPDX-FileCopyrightText: 2026 Wilson Snyder
// SPDX-License-Identifier: CC0-1.0

// verilator lint_off WIDTHEXPAND
// verilator lint_off WIDTHTRUNC

module t;
  task automatic signed_output(output logic signed [7:0] value);
    value = -8'sd2;
  endtask
  task automatic unsigned_output(output logic [7:0] value);
    value = 8'hfe;
  endtask
  task automatic signed_inout(inout logic signed [7:0] value);
    if (value !== -8'sd2) $stop;
    value = -8'sd3;
  endtask
  initial begin
    logic [31:0] u;
    logic signed [31:0] s;
    signed_output(u);
    if (u !== 32'hfffffffe) $stop;
    signed_inout(u);
    if (u !== 32'hfffffffd) $stop;
    signed_output(s);
    if (s !== -32'sd2) $stop;
    unsigned_output(s);
    if (s !== 32'h000000fe) $stop;
    unsigned_output(u);
    if (u !== 32'h000000fe) $stop;
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
