// DESCRIPTION: Verilator: Check termination of ranged Boolean sequence alternatives
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

module t;
  bit clk;
  always #5 clk = !clk;
  bit start, guard_value, a, b, c;
  int failures;

  sequence either_end;
    a or b;
  endsequence

  assert property (@(posedge clk) start |=> guard_value throughout (##[0:$] (either_end or c)))
  else failures++;

  task automatic tick(bit enable, bit guard_bit, bit [2:0] endpoints);
    @(negedge clk);
    start = enable;
    guard_value = guard_bit;
    {a, b, c} = endpoints;
  endtask

  initial begin
    // Each endpoint satisfies the pending attempt. A later guard drop is harmless.
    for (int i = 0; i < 3; i++) begin
      tick(1, 1, 0);
      repeat (i) tick(0, 1, 0);
      tick(0, 1, 3'b001 << i);
      tick(0, 0, 0);
      tick(0, 1, 0);
      if (failures != 0) $stop;
    end
    // A guard drop before a match, or on its endpoint, rejects exactly once.
    tick(1, 1, 0);
    tick(0, 0, 0);
    tick(0, 1, 1);
    if (failures != 1) $stop;
    tick(1, 1, 0);
    tick(0, 1, 0);
    tick(0, 0, 2);
    tick(0, 1, 0);
    if (failures != 2) $stop;
    $write("*-* All Finished *-*\n");
    $finish;
  end
endmodule
