// DESCRIPTION: Verilator: SystemVerilog regression test
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

module checks #(parameter int Delay = 1, parameter bit Guarded = 0)
  (input bit clk, running, gate, other_gate, early, late, hold);
  int passed_ab, failed_ab, passed_ba, failed_ba;
  int wanted_pass, wanted_fail, overlap, coincident;
  bit [Delay-1:0] pending;
  wire interval_ok = !Guarded || hold;

  assert property (@(posedge clk) disable iff (!running)
      interval_ok throughout (gate and ((early or (1 ##Delay late)) and other_gate)))
    ++passed_ab; else ++failed_ab;
  assert property (@(posedge clk) disable iff (!running)
      interval_ok throughout (((1 ##Delay late) or early) and (other_gate and gate)))
    ++passed_ba; else ++failed_ba;

  always @(posedge clk or negedge running) begin
    bit [Delay-1:0] next_pending;
    if (!running) pending = '0;
    else begin
      next_pending = '0;
      // Judge every live start once. Its gates were sampled when it entered.
      for (int age = 1; age <= Delay; ++age) begin
        if (pending[age-1]) begin
          if (!interval_ok) ++wanted_fail;
          else if (age == Delay) begin
            if (late) ++wanted_pass;
            else ++wanted_fail;
          end else next_pending[age] = 1;
        end
      end
      if (!interval_ok || !gate || !other_gate) ++wanted_fail;
      else if (early) ++wanted_pass;
      else next_pending[0] = 1;
      if ($countones(pending) >= 2) ++overlap;
      if (interval_ok && pending[Delay-1] && late && (!gate || !other_gate)) ++coincident;
      pending = next_pending;
    end
  end
  always @(negedge clk) begin
    if (passed_ab != wanted_pass || passed_ba != wanted_pass ||
        failed_ab != wanted_fail || failed_ba != wanted_fail)
      $fatal(1, "N=%0d guard=%b tick=%0t: expected %0d/%0d, got %0d/%0d and %0d/%0d",
             Delay, Guarded, $time, wanted_pass, wanted_fail, passed_ab, failed_ab, passed_ba, failed_ba);
  end
endmodule

module t;
  bit clk, running, gate, other_gate, early, late, hold;
  checks #(.Delay(1)) short_check(.*);
  checks #(.Delay(4)) long_check(.*);
  checks #(.Delay(4), .Guarded(1)) guarded_check(.*);

  initial begin
    for (int tick = 0; tick < 256; ++tick) begin
      running = tick % 23 != 18;
      gate = tick % 9 != 6;
      other_gate = tick % 11 != 7;
      hold = tick % 13 != 5;
      early = tick % 5 == 3;
      late = tick % 4 != 2;
      #1 clk = 1;
      #1 clk = 0;
      #1;
    end
    if (long_check.overlap == 0 || guarded_check.overlap == 0 ||
        long_check.coincident == 0 || guarded_check.coincident == 0) $fatal(1, "missing overlap");
    if (short_check.passed_ab != 154 || short_check.failed_ab != 83 ||
        long_check.passed_ab != 134 || long_check.failed_ab != 81 ||
        guarded_check.passed_ab != 95 || guarded_check.failed_ab != 125)
      $fatal(1, "unexpected final attempt counts");
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
