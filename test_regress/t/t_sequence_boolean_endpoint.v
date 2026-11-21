// DESCRIPTION: Verilator: SystemVerilog regression test
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

module t;
  bit clk, active, a, b, guard_bit, cancel;
  int property_hits, sequence_hits, antecedent_failures;
  int want_hits, want_ante;
  cover property (@(posedge clk) disable iff (!active)
    ((guard_bit throughout a) or b)) ++property_hits;
  cover sequence (@(posedge clk) disable iff (!active)
    ((guard_bit throughout a) or b)) ++sequence_hits;
  assert property (@(posedge clk) disable iff (!active)
    ((guard_bit throughout a) or b) |-> !cancel) else ++antecedent_failures;
  initial begin
    for (int tick = 0; tick < 96; ++tick) begin
      active = tick % 13 != 7;
      {guard_bit,a,b,cancel} = 4'(tick ^ (tick >> 3));
      if (active && ((guard_bit && a) || b)) begin
        ++want_hits;
        if (cancel) ++want_ante;
      end
      #1 clk = 1; #1 clk = 0; #1;
      if (property_hits != want_hits || sequence_hits != want_hits ||
          antecedent_failures != want_ante)
        $fatal(1, "tick %0d: property %0d sequence %0d expected %0d, failures %0d expected %0d",
               tick, property_hits, sequence_hits, want_hits, antecedent_failures, want_ante);
    end
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
