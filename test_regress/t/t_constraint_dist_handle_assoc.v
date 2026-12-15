// DESCRIPTION: Verilator: Verilog Test module
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 Antmicro
// SPDX-License-Identifier: CC0-1.0

class ClockConfig;
  rand int unsigned freqs[string];
endclass
class Bench;
  rand ClockConfig cfgs[$];
  constraint frequencies {
    cfgs.size() == 2;
    foreach (cfgs[i]) {
      cfgs[i].freqs["periph_bus"] dist { [4:6] :/ 2, 8 :/ 1 };
      cfgs[i].freqs["core_bus"] dist { 10 :/ 1, 12 :/ 1 };
    }
  }
endclass
module t;
  initial begin
    Bench b;
    ClockConfig c;
    b = new;
    repeat (2) begin
      c = new;
      c.freqs["periph_bus"] = 0;
      c.freqs["core_bus"] = 0;
      b.cfgs.push_back(c);
    end
    repeat (4) begin
      if (b.randomize() != 1) $fatal;
      foreach (b.cfgs[i]) begin
        if (!(b.cfgs[i].freqs["periph_bus"] inside {[4:6], 8})) $fatal;
        if (!(b.cfgs[i].freqs["core_bus"] inside {10, 12})) $fatal;
      end
    end
    $write("*-* All Finished *-*\n");
    $finish;
  end
endmodule
