// DESCRIPTION: Observe changes in resolved tristate values
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

module t;
  bit [1:0] enable;
  bit [1:0] value;
  bit other_enable;
  tri [1:0] bus_line;
  assign bus_line[0] = enable[0] ? value[0] : 1'bz;
  assign bus_line[1] = enable[1] ? value[1] : 1'bz;
  assign bus_line[0] = other_enable ? 1'b0 : 1'bz;
  tri1 pulled;
  assign pulled = enable[1] ? value[1] : 1'bz;

  bit armed;
  int whole, low, high, pair_count, pulled_count, guarded;
  always @(bus_line) whole++;
  always @(bus_line[0]) low++;
  always begin
    @(bus_line[1]);
    high++;
  end
  always @({bus_line[1], bus_line[0]}) pair_count++;
  always @(pulled) pulled_count++;
  always @(bus_line[0] iff armed) guarded++;

  task automatic check(input int exp_whole, exp_low, exp_high, exp_pulled);
    if (whole != exp_whole || low != exp_low || high != exp_high || pair_count != exp_whole
        || pulled_count != exp_pulled) begin
      $display("whole/low/high/concatenation/pull counts: %0d %0d %0d %0d %0d",
               whole, low, high, pair_count, pulled_count);
      $stop;
    end
  endtask

  initial begin
    #1;  // Start after resolving the initial pull.
    whole = 0;
    low = 0;
    high = 0;
    pair_count = 0;
    pulled_count = 0;
    guarded = 0;
    armed = 1;
    value = 3;
    #1 check(0, 0, 0, 0);
    value = 0;
    #1 check(0, 0, 0, 0);

    enable = 1;  // Z to driven zero
    #1 check(1, 1, 0, 0);
    if (guarded != 1) $stop;
    armed = 0;
    other_enable = 1;
    #1 check(1, 1, 0, 0);
    enable = 0;  // Still driven by the other zero
    #1 check(1, 1, 0, 0);
    other_enable = 0;
    #1 check(2, 2, 0, 0);
    if (guarded != 1) $stop;
    armed = 1;

    value = 2;
    enable = 2;  // The pulled net stays at one.
    #1 check(3, 2, 1, 0);
    value = 0;
    #1 check(4, 2, 2, 1);
    enable = 0;
    #1 check(5, 2, 3, 2);
    if (guarded != 1) $stop;
    $write("*-* All Finished *-*\n");
    $finish;
  end
endmodule
