// DESCRIPTION: Verilator: Verilog Test module
//
// This file ONLY is placed under the Creative Commons Public Domain
// SPDX-FileCopyrightText: 2025 Wilson Snyder
// SPDX-License-Identifier: CC0-1.0

// Test for --binary --vpi runtime library loading.  The design provides its
// own clock (so the simulation has Verilog event activity); the VPI library
// (t_flag_main_vpi.cpp), loaded at runtime via +verilator+vpi+, observes
// 'count' and reports the tenth tick through vpi_done. The HDL checks the
// count and ends the simulation.
module t;

  reg clk  /*verilator public_flat_rw*/;
  reg [31:0] count  /*verilator public_flat_rw*/;
  bit vpi_done  /*verilator public_flat_rw*/;

  initial begin
    clk = 0;
    count = 0;
  end

  // Self-driving clock: the design itself keeps the simulation alive
  always #5 clk = ~clk;

  always @(posedge clk) count <= count + 1;

  always @(posedge vpi_done) begin
    if (count != 10) $fatal(1, "VPI callback reported count %0d", count);
    $display("*-* All Finished *-*");
    $finish;
  end

  initial begin
    #105;
    $fatal(1, "VPI callback did not report the tenth tick");
  end
endmodule
