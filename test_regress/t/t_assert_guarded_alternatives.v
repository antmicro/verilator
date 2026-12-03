// DESCRIPTION: Verilator: Guarded alternatives retire each qualifying attempt
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

module t;
  bit clk, start, guard_bit = 1, early_hit, late_hit, reset;
  int passes[4], failures[4], expected_pass[4], expected_fail[4];
  int active[4][$];
  int tick, nba_tick;
  default clocking cb @(posedge clk); endclocking
  always @(posedge clk) nba_tick <= nba_tick + 1;

  always #5 clk = !clk;

  // N = 1 also tests simultaneous acceptance of a late start and a new early start.
  a: assert property (@(posedge clk) disable iff (reset)
                      start |-> guard_bit throughout (early_hit or ##1 late_hit))
      passes[0]++; else failures[0]++;
  b: assert property (@(posedge clk) disable iff (reset)
                      start |-> guard_bit throughout ((##[3:3] late_hit) or ##0 early_hit))
      passes[1]++; else failures[1]++;
  c: assert property (@(posedge clk) disable iff (reset)
                      start |-> guard_bit throughout ((##[0:$] early_hit) or ##3 late_hit))
      passes[2]++; else failures[2]++;

  d: assert property (@(posedge clk) disable iff (reset)
                      start |-> guard_bit throughout (##[0:$] early_hit))
  begin
    if (nba_tick != $sampled(nba_tick) + 1 || nba_tick != $past(nba_tick) + 2) $stop;
    passes[3]++;
  end else begin
    if (nba_tick != $sampled(nba_tick) + 1 || nba_tick != $past(nba_tick) + 2) $stop;
    failures[3]++;
  end

  task automatic check(bit s, bit g, bit e, bit l);
    @(negedge clk);
    start = s; guard_bit = g; early_hit = e; late_hit = l;
    foreach (active[k]) begin
      if (s) active[k].push_back(tick);
      for (int j = active[k].size() - 1; j >= 0; j--) begin
        int age = tick - active[k][j];
        int deadline = k == 0 ? 1 : 3;
        if (!g) begin
          expected_fail[k]++;
          active[k].delete(j);
        end else if ((e && (k >= 2 || age == 0)) || (l && k != 3 && age == deadline)) begin
          expected_pass[k]++;
          active[k].delete(j);
        end else if (age == deadline && k < 2) begin
          expected_fail[k]++;
          active[k].delete(j);
        end
      end
    end
    @(posedge clk); #1;
    if (passes != expected_pass || failures != expected_fail)
      $fatal(1, "tick %0d pass %p expected %p fail %p expected %p",
             tick, passes, expected_pass, failures, expected_fail);
    tick++;
  endtask

  initial begin
    $assertvacuousoff(0);
    check(1,1,0,0); check(1,1,0,0); check(1,1,1,1);
    check(1,1,0,1); check(1,1,0,1); check(0,0,1,1);
    check(1,1,0,0); check(1,1,0,0); check(1,1,0,0);
    check(0,1,0,1); check(0,0,0,0);
    check(1,1,0,0); check(1,1,0,0);
    // Asynchronous disable aborts both pending attempts between clock events.
    #1; reset=1; #1; reset=0;
    foreach (active[k]) active[k].delete();
    check(0,0,0,0);
    check(1,1,0,0); check(0,1,0,0); check(0,1,0,0);
    check(0,1,0,0); check(0,1,1,0); check(0,0,0,0);
    check(1,1,0,0); check(1,1,0,0);
    // Kill two attempts in c while its siblings continue.
    $assertkill(0, c);
    active[2].delete();
    #1; $asserton(0, c);
    check(0,0,0,0);
    check(1,1,0,0); check(0,1,1,0);
    $write("*-* All Finished *-*\n");
    $finish;
  end
endmodule
