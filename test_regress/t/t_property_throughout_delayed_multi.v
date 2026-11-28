// DESCRIPTION: Verilator: Check candidate retries and expiry for delayed multi-cycle throughout
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

// The guard and value must hold on both samples. A failed candidate can retry
// within the start window; the candidate at its final position can finish later.
module t;
  bit clk;
  always #5 clk = !clk;
  bit start, guard_bit, value;
  int cycle, bounded_fails, eventual_fails, bounded_hits, eventual_hits;
  bit [31:0] bounded_fail_at, bounded_hit_at, eventual_hit_at;

  assert property (@(posedge clk) start |-> ##[0:3] (guard_bit throughout (value ##1 value)))
  else begin
    bounded_fails++;
    bounded_fail_at[cycle] = 1;
  end
  assert property (@(posedge clk) start |-> ##[0:$] (guard_bit throughout (value ##1 value)))
  else eventual_fails++;
  cover property (@(posedge clk) start ##[0:3] (guard_bit throughout (value ##1 value))) begin
    bounded_hits++;
    bounded_hit_at[cycle] = 1;
  end
  cover property (@(posedge clk) start ##[0:$] (guard_bit throughout (value ##1 value))) begin
    eventual_hits++;
    eventual_hit_at[cycle] = 1;
  end

  always @(negedge clk) begin
    cycle++;
    start = cycle inside {5, 12, 22};
    // Start 5 matches at 8..9 after the guard drops on the 6..7 candidate.
    // The last bounded candidates of starts 12 and 22 finish unsuccessfully
    // at 16 and 26. Only the unbounded attempt can use the match at 18..19.
    value = cycle inside {[5:9], 15, [18:19], 25};
    guard_bit = cycle inside {6, 8, 9, 15, 18, 19, 25};
    if (cycle == 30) begin
      if (bounded_fails != 2 || bounded_fail_at != ((1 << 16) | (1 << 26))
          || eventual_fails != 0 || bounded_hits != 1 || bounded_hit_at != (1 << 9)
          || eventual_hits != 2 || eventual_hit_at != ((1 << 9) | (1 << 19))) $stop;
      $write("*-* All Finished *-*\n");
      $finish;
    end
  end
endmodule
