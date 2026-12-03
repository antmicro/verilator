// DESCRIPTION: Verilator: SystemVerilog regression test
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

module checks #(parameter int DELAY = 1) (input bit clk, active, a, b, guard_bit);
  int pass_ab, fail_ab, pass_ba, fail_ba;
  int nested_pass, nested_fail, want_nested_pass, want_nested_fail;
  bit [DELAY-1:0] nested_pending;
  int expect_pass, expect_fail;
  bit [DELAY-1:0] pending;
  assert property (@(posedge clk) disable iff (!active)
    (guard_bit throughout a) or (1'b1 ##DELAY b))
    ++pass_ab; else ++fail_ab;
  assert property (@(posedge clk) disable iff (!active)
    (1'b1 ##DELAY b) or (a && guard_bit))
    ++pass_ba; else ++fail_ba;
  assert property (@(posedge clk) disable iff (!active)
    ((guard_bit throughout a) and b) or (1'b1 ##DELAY b))
    ++nested_pass; else ++nested_fail;
  always @(posedge clk or negedge active) begin
    if (!active) begin
      pending = '0;
      nested_pending = '0;
    end
    else begin
      expect_pass += int'(guard_bit && a) + int'(pending[DELAY-1] && b);
      expect_fail += int'(pending[DELAY-1] && !b);
      want_nested_pass += int'(guard_bit && a && b) + int'(nested_pending[DELAY-1] && b);
      want_nested_fail += int'(nested_pending[DELAY-1] && !b);
      nested_pending = (nested_pending << 1) | DELAY'(!(guard_bit && a && b));
      pending = (pending << 1) | DELAY'(!(guard_bit && a));
    end
  end
  always @(negedge clk) begin
    if (pass_ab != expect_pass || pass_ba != expect_pass ||
        fail_ab != expect_fail || fail_ba != expect_fail ||
        nested_pass != want_nested_pass || nested_fail != want_nested_fail)
      $fatal(1,"delay=%0d t=%0t expect=%0d/%0d ab=%0d/%0d ba=%0d/%0d",
                DELAY,$time,expect_pass,expect_fail,pass_ab,fail_ab,pass_ba,fail_ba);
  end
endmodule

module t;
  bit clk, active, a, b, guard_bit;
  checks #(.DELAY(1)) short_check(.*);
  checks #(.DELAY(4)) long_check(.*);
  initial begin
    for (int tick = 0; tick < 128; ++tick) begin
      active = tick % 13 != 7;
      {guard_bit,a,b} = 3'(tick ^ (tick >> 3));
      #1 clk = 1;
      #1 clk = 0;
      #1;
    end
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
