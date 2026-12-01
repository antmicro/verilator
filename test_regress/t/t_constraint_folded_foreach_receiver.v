// DESCRIPTION: Verilator: Verilog Test module
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

class item;
endclass
class config_item extends item;
  rand bit [1:0] mode;
  rand bit [7:0] lower[2], upper[2];
  constraint thresholds {
    if (mode == 2) {
      foreach (lower[i]) lower[i] > 8;
      foreach (upper[i]) upper[i] > lower[i];
    } else if (mode == 1) {
      foreach (lower[i]) lower[i] < 10;
      foreach (upper[i]) upper[i] < 12;
    } else {
      foreach (lower[i]) lower[i] == 5;
    }
  }
endclass
class parent_item;
  rand item member;
endclass
module t;
  initial begin
    parent_item p;
    config_item c;
    p = new();
    c = new();
    p.member = c;
    for (int selector = 0; selector < 4; ++selector) begin
      c.mode = selector[1:0];
      c.mode.rand_mode(0);
      if (p.randomize() != 1) $fatal(1, "solve failed for selector %0d", selector);
      foreach (c.lower[i]) begin
        case (selector)
          2: if (!(c.lower[i] > 8 && c.upper[i] > c.lower[i])) $fatal;
          1: if (!(c.lower[i] < 10 && c.upper[i] < 12)) $fatal;
          default: if (c.lower[i] != 5) $fatal;
        endcase
      end
    end
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
