// DESCRIPTION: Verilator: Verilog Test module
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

module t;
  initial begin
    bit [3:0] values[];
    bit [3:0] queue[$:4];
    int empty_weight, three_weight;
    int threes;
    for (int i = 0; i < 160; ++i) begin
      empty_weight = (i < 16) ? 0 : 1;
      three_weight = ((i >= 16) && (i < 32)) ? 0 : 15;
      if (std::randomize(values) with {
            values.size() dist {0 := empty_weight, 3 := three_weight};
            foreach (values[k]) values[k] == 4'(k);
          } != 1) $stop;
      if (!(values.size() inside {0, 3})) $stop;
      if (empty_weight == 0 && values.size() != 3) $stop;
      if (three_weight == 0 && values.size() != 0) $stop;
      foreach (values[k]) if (values[k] != 4'(k)) $stop;
      if (i >= 32) threes += int'(values.size() == 3);
    end
    if (threes < 100) $stop;

    // When the distribution is unsatisfiable, retain the previous queue size.
    // A positive weight permits a different size and its elements must be solved.
    for (int i = 0; i < 2; ++i) begin
      queue = '{0, 0};
      three_weight = i;
      if (std::randomize(queue) with {
            soft queue.size() dist {3 := three_weight};
            foreach (queue[k]) queue[k] == 4'(k + 1);
          } != 1) $stop;
      if (queue.size() != 2 + i) $stop;
      foreach (queue[k]) if (queue[k] != 4'(k + 1)) $stop;
    end
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
