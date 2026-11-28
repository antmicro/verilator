// DESCRIPTION: Verilator: Check independent completion of overlapping throughout attempts
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

// Two starts one clock apart cannot both claim a three-sample suffix that
// began at the older start. The younger attempt can match later or fail if
// its own outer guard drops. A completed older attempt can do neither again.
module t;
  bit clk;
  always #5 clk = !clk;
  bit start, outer_guard, inner_guard, value;
  int cycle, hits, failures, common_hits;
  bit common_start, common_value;
  cover property (@(posedge clk) common_start ##[0:$]
                  (common_value throughout (common_value ##1 common_value)))
    common_hits++;
  bit [31:0] hit_at, fail_at;

  sequence guarded_wait;
    outer_guard throughout (1'b1 ##[0:$] (inner_guard throughout (value ##1 value ##1 value)));
  endsequence
  assert property (@(posedge clk) start |-> guarded_wait) else begin
    failures++;
    fail_at[cycle] = 1;
  end
  cover property (@(posedge clk) start ##0 guarded_wait) begin
    hits++;
    hit_at[cycle] = 1;
  end

  always @(negedge clk) begin
    cycle++;
    // Two eligible attempts complete together; a later suffix has no live attempts.
    common_start = cycle inside {2, 3};
    common_value = cycle inside {7, 8, 15, 16};
    start = cycle inside {5, 6, 22, 23};
    // 5..7 serves start 5. Start 6 is too young and waits for 11..13.
    // Start 22 matches at 24; younger start 23 alone fails when outer drops
    // at 25. Extra valid suffixes 17..19 and 27..29 have no live attempts.
    value = cycle inside {[5:7], [11:13], [17:19], [22:24], [27:29]};
    inner_guard = value;
    outer_guard = cycle != 25;
    if (cycle == 31) begin
      if (common_hits != 2 || hits != 3 || hit_at != ((1 << 7) | (1 << 13) | (1 << 24))
          || failures != 1 || fail_at != (1 << 25)) begin
        $display("hits=%0d at=%h, failures=%0d at=%h", hits, hit_at, failures, fail_at);
        $stop;
      end
      $write("*-* All Finished *-*\n");
      $finish;
    end
  end
endmodule
