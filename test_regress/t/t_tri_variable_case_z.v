// DESCRIPTION: Verilator: Case equality with Z on a procedurally written variable
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 Wilson Snyder
// SPDX-License-Identifier: CC0-1.0

module t;
  logic [1:0] count;
  logic tri_value;
  int binary_count, z_count;

  initial begin
    binary_count = 0;
    z_count = 0;
    for (int step = 0; step < 4; ++step) begin
      count = 2'(step);
      tri_value = (step == 3) ? 1'bz : count[0];
      #1;
      for (int idx = 0; idx < 2; ++idx) begin
        if (count[idx] === 1'bz) ++z_count;
        else ++binary_count;
      end
      if (count !== 2'(step)) $stop;
      if ((1'bz !== tri_value) != (step != 3)) $stop;
    end
    if (binary_count != 8 || z_count != 0)
      $fatal(1, "binary=%0d z=%0d", binary_count, z_count);
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
