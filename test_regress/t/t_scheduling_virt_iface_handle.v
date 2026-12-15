// DESCRIPTION: Verilator: Verilog Test module
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 Antmicro
// SPDX-License-Identifier: CC0-1.0

interface lane_if;
  bit data;
endinterface

module t;
  lane_if a ();
  lane_if b ();
  virtual lane_if selected;
  int changes;

  always @(selected) changes++;

  initial begin
    #1;
    selected = a;
    #1;
    if (changes != 1) $stop;
    selected.data = 1;
    #1;
    if (changes != 1) $stop;
    selected = a;
    #1;
    if (changes != 1) $stop;
    selected = b;
    #1;
    if (changes != 2) $stop;
    selected = null;
    #1;
    if (changes != 3) $stop;
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
