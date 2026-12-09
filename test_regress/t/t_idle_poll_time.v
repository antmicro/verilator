// DESCRIPTION: Verilator: Event controls that observe idle time slots
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 Wilson Snyder
// SPDX-License-Identifier: CC0-1.0

module t #(parameter int USE_WAIT = 0);
  timeunit 1ns;
  timeprecision 1ns;
  bit enabled;
  int polls;
  time observed;

  always begin
    if (enabled) ++polls;
    #1;
  end

  if (USE_WAIT != 0) begin
    initial begin
      wait ($time >= 5);
      observed = $time;
    end
  end else begin
    always @(posedge ($realtime == 8.0)) observed = $time;
  end

  initial begin
    #100;
    enabled = 1;
    #3;
    if (observed != (USE_WAIT != 0 ? 5 : 8) || polls == 0) $fatal(1, "observed %0d", observed);
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
