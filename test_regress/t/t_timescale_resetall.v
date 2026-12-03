// DESCRIPTION: Verilator: Verilog Test module
//
// This file ONLY is placed under The Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

`timescale 1ps/1ps
module fine(output bit done);
  initial #1 done = 1;
endmodule

`timescale 10ns/1ns
module coarse(output bit done);
  initial #1 done = 1;
endmodule

`resetall
module restored(output bit done);
  initial #1 done = 1;
endmodule

`timescale 1ns/100ps
module t;
  wire fine_done, coarse_done, restored_done;
  fine f(fine_done);
  coarse c(coarse_done);
  restored r(restored_done);

  initial begin
    @(posedge fine_done);
    if ($rtoi($realtime * 1000.0 + 0.5) != 1) $stop;
    @(posedge restored_done);
    if ($realtime != 1.0) $stop;
    @(posedge coarse_done);
    if ($realtime != 10.0) $stop;
    #1step;
    if ($rtoi(($realtime - 10.0) * 1000.0 + 0.5) != 1) $stop;
    $write("*-* All Finished *-*\n");
    $finish;
  end
endmodule
