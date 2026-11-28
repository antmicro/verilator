// DESCRIPTION: Verilator: SystemVerilog regression test
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

module t;
  bit clk, active, guard_bit, left_bit, right_bit;
  int expanded_fails, original_fails, delayed_fails, reference_fails;
  int nested_fails, want_nested;
  bit pending_nested;
  assert property (@(posedge clk) disable iff (!active)
    (guard_bit throughout left_bit) and (1'b1 ##1 right_bit))
    else ++original_fails;
  assert property (@(posedge clk) disable iff (!active)
    (guard_bit && left_bit) and (1'b1 ##1 right_bit))
    else ++expanded_fails;
  assert property (@(posedge clk) disable iff (!active)
    ((guard_bit throughout left_bit) or right_bit) and (1'b1 ##1 right_bit))
    else ++nested_fails;
  always @(posedge clk) begin
    want_nested += int'(!((guard_bit && left_bit) || right_bit)) +
                   int'(pending_nested && !right_bit);
    pending_nested = (guard_bit && left_bit) || right_bit;
  end
  assert property (@(posedge clk) disable iff (!active)
    guard_bit throughout ((left_bit ##1 right_bit) and (right_bit ##1 left_bit)))
    else ++delayed_fails;
  assert property (@(posedge clk) disable iff (!active)
    (guard_bit && left_bit && right_bit) ##1 (guard_bit && right_bit && left_bit))
    else ++reference_fails;
  initial begin
    active = 1;
    for (int i=0; i<128; ++i) begin
      {guard_bit,left_bit,right_bit} = 3'(i ^ (i >> 3));
      #1 clk=1;
      #1 clk=0;
      if (nested_fails != want_nested) $fatal(1, "tick %0d: got %0d expected %0d", i,
                                              nested_fails, want_nested);
    end
    if (original_fails != 112 || expanded_fails != 112 ||
        delayed_fails != 128 || reference_fails != 128)
      $fatal(1, "and %0d/%0d guarded %0d/%0d", original_fails, expanded_fails,
             delayed_fails, reference_fails);
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
