// DESCRIPTION: Verilator: Verilog Test module
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 Wilson Snyder
// SPDX-License-Identifier: CC0-1.0

package pkg;
  int q;
  int stimulus;
  int items[$];
  bit wait_done;
  bit module_done;
  bit program_done;
  class sampler;
    static task sample(bit from_program);
      #2;
      if (q != (from_program ? 17 : 0)) $stop;
      if (from_program) program_done = 1;
      else module_done = 1;
    endtask
  endclass
endpackage

program p(input wire clk, input wire [31:0] doubled);
  initial begin
    fork
      begin
        wait (pkg::items.size() != 0);
        if ($time != 1) $stop;
        pkg::wait_done = 1;
      end
    join_none
    if (pkg::q != 3) $stop;
    fork
      pkg::sampler::sample(1);
      begin
        @(posedge clk);
        if (pkg::q != 17) $stop;
      end
    join
    if (!(pkg::module_done && pkg::program_done && pkg::wait_done)) $stop;
    pkg::stimulus = 7;
    // Re-Inactive precedes reentry to Active, where the continuous assignment runs.
    #0;
    if (doubled != 0) $stop;
    wait (doubled == 14);
    if ($time != 2) $stop;
    #0;
    if (doubled != 14) $stop;
    $write("*-* All Finished *-*\n");
  end
endprogram

module t;
  bit launch, clk;
  wire [31:0] doubled = pkg::stimulus * 2;
  p pr(clk, doubled);
  initial begin
    pkg::q = 3;
    #1;
    pkg::q = 0;
    launch = 1;
    pkg::items.push_back(123);
    #1 clk = 1;
  end
  always @(posedge launch) pkg::q <= #1 17;
  initial pkg::sampler::sample(0);
  initial #10 $stop;
endmodule
