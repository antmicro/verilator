// DESCRIPTION: Verilator: Check concurrent sequence/implication property outcomes
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

module t;
  bit clk, reset = 1;
  bit a, b, y, guard_bit, c;
  int and_pass, and_fail, or_pass, or_fail, seq_pass, seq_fail, flat_pass, flat_fail;
  always #5 clk = !clk;

  assert property (@(posedge clk) disable iff (reset)
      ((c throughout b) |-> y) and (guard_bit throughout a)) ++and_pass;
  else ++and_fail;
  assert property (@(posedge clk) disable iff (reset)
      ((c throughout b) |-> y) or (guard_bit throughout a)) ++or_pass;
  else ++or_fail;
  assert property (@(posedge clk) disable iff (reset)
      (guard_bit throughout (a ##1 a)) and ((c throughout (b ##1 b)) |-> y)) ++seq_pass;
  else ++seq_fail;
  assert property (@(posedge clk) disable iff (reset)
      (((c && b) ##1 (c && b)) |-> y) and ((guard_bit && a) ##1 (guard_bit && a))) ++flat_pass;
  else ++flat_fail;

  initial begin
    bit pending, previous_ant, required_now, ant_now, endpoint_ok, and_ok, or_ok;
    int expected_and_pass, expected_and_fail, expected_or_pass, expected_or_fail;
    int expected_seq_pass, expected_seq_fail;
    // Present every pair of five-bit samples. Interrupt some live attempts.
    for (int i = 0; i < 2048; ++i) begin
      @(negedge clk);
      {guard_bit, c, a, b, y} = i[0] ? i[5:1] : i[10:6];
      reset = i % 127 == 13;
      required_now = guard_bit && a;
      ant_now = c && b;
      and_ok = required_now && (!ant_now || y);
      or_ok = required_now || !ant_now || y;
      endpoint_ok = required_now && (!(previous_ant && ant_now) || y);
      if (!reset) begin
        expected_and_pass += int'(and_ok);
        expected_and_fail += int'(!and_ok);
        expected_or_pass += int'(or_ok);
        expected_or_fail += int'(!or_ok);
        expected_seq_pass += int'(pending && endpoint_ok);
        // A new start and the previous start can fail on this same clock.
        expected_seq_fail += int'(!required_now) + int'(pending && !endpoint_ok);
      end
      pending = !reset && required_now;
      previous_ant = ant_now;
      @(posedge clk);
      #1;
      if (and_pass != expected_and_pass || and_fail != expected_and_fail)
        $fatal(1, "Step %0d: and pass/fail %0d/%0d expected %0d/%0d",
               i, and_pass, and_fail, expected_and_pass, expected_and_fail);
      if (or_pass != expected_or_pass || or_fail != expected_or_fail)
        $fatal(1, "Step %0d: or pass/fail %0d/%0d expected %0d/%0d",
               i, or_pass, or_fail, expected_or_pass, expected_or_fail);
      if (seq_pass != expected_seq_pass || seq_fail != expected_seq_fail ||
          flat_pass != expected_seq_pass || flat_fail != expected_seq_fail)
        $fatal(1, "Step %0d: and pass/fail %0d/%0d and %0d/%0d expected %0d/%0d",
               i, seq_pass, seq_fail, flat_pass, flat_fail, expected_seq_pass, expected_seq_fail);
    end
    $write("*-* All Finished *-*\n");
    $finish;
  end
endmodule
