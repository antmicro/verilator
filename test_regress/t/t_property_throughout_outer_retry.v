// DESCRIPTION: Verilator: Check outer throughout guards across ranged candidate lifetimes
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

// A guard outside a ranged delay applies to the entire attempt. A guard inside
// it applies only to its two-sample candidate, so a later candidate can retry.
module t;
  bit clk;
  always #5 clk = !clk;
  bit start, outer_guard, inner_guard, value;
  int cycle, bounded_fails, eventual_fails, bounded_hits, eventual_hits;
  bit [63:0] bounded_fail_at, eventual_fail_at, bounded_hit_at, eventual_hit_at;

  sequence bounded;
    outer_guard throughout (1'b1 ##[0:3] (inner_guard throughout (value ##1 value)));
  endsequence
  sequence eventual;
    outer_guard throughout (1'b1 ##[0:$] (inner_guard throughout (value ##1 value)));
  endsequence
  assert property (@(posedge clk) start |-> bounded) else begin
    bounded_fails++;
    bounded_fail_at[cycle] = 1;
  end
  assert property (@(posedge clk) start |-> eventual) else begin
    eventual_fails++;
    eventual_fail_at[cycle] = 1;
  end
  cover property (@(posedge clk) start ##0 bounded) begin
    bounded_hits++;
    bounded_hit_at[cycle] = 1;
  end
  cover property (@(posedge clk) start ##0 eventual) begin
    eventual_hits++;
    eventual_hit_at[cycle] = 1;
  end

  always @(negedge clk) begin
    cycle++;
    start = cycle inside {5, 12, 22, 28};
    // The outer guard drops at 7; 8..9 cannot revive the first attempt.
    // The fresh start at 12 retries after 14 and matches at 15..16. A drop
    // at 17 must not fail this completed attempt. Start 22 fails immediately.
    // The final bounded candidate at 31 expires at 32; only the unbounded
    // attempt can use the later valid samples at 33..34.
    outer_guard = cycle inside {5, 6, [8:16], [18:21], [23:39]};
    value = cycle inside {[5:9], [12:16], [22:26], 31, 33, 34};
    inner_guard = cycle inside {6, 8, 9, 13, 15, 16, 24, 25, 31, 33, 34};
    if (cycle == 39) begin
      if (bounded_fails != 3 || bounded_fail_at != ((64'd1 << 7) | (64'd1 << 22) | (64'd1 << 32))
          || eventual_fails != 2 || eventual_fail_at != ((64'd1 << 7) | (64'd1 << 22))
          || bounded_hits != 1 || bounded_hit_at != (64'd1 << 16)
          || eventual_hits != 2 || eventual_hit_at != ((64'd1 << 16) | (64'd1 << 34))) $stop;
      $write("*-* All Finished *-*\n");
      $finish;
    end
  end
endmodule
