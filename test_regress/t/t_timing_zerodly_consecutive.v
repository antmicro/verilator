// DESCRIPTION: Verilator: Verilog Test module
//
// This file ONLY is placed under the Creative Commons Public Domain
// SPDX-FileCopyrightText: 2024 Antmicro
// SPDX-License-Identifier: CC0-1.0

module t;
  bit a;
  bit inverse;
  bit sampled;
  always_comb inverse = !a;
  always begin
    @(a);
    sampled = !a;
  end

  initial begin
    #0;
    #0;
    #1;
    if (!inverse || sampled) $stop;
    a = 1;
    #0;
    if (inverse || sampled) $stop;
    a = 0;
    #0;
    if (!inverse || !sampled) $stop;
    $write("*-* All Finished *-*\n");
    $finish;
  end
endmodule
