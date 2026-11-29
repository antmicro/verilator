// DESCRIPTION: Preserve stored-variable observers until their first change
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

module watcher(input bit tick, next_value, output bit copied, inverted, copy_star, inverted_star);
  bit data;
  always @(posedge tick) data <= next_value;
  always @(data) copied = data;
  always @(data) inverted = !data;
  always @* copy_star = data;
  always @* inverted_star = !data;
endmodule

module t;
  bit initialized = 1;
  bit explicit_copy, implicit_copy, comb_copy;
  bit gate, initialized_output = 1, initialized_output_star = 1;
  always @(initialized) explicit_copy = initialized;
  always @* implicit_copy = initialized;
  always_comb comb_copy = initialized;
  always @(gate) initialized_output = gate;
  always @* initialized_output_star = gate;
  bit tick_a, tick_b, next_a, next_b;
  wire [3:0] outputs_a, outputs_b;
  watcher first(tick_a, next_a, outputs_a[3], outputs_a[2], outputs_a[1], outputs_a[0]);
  watcher second(tick_b, next_b, outputs_b[3], outputs_b[2], outputs_b[1], outputs_b[0]);
  task automatic check(input bit [3:0] expected_a, expected_b);
    if (outputs_a !== expected_a || outputs_b !== expected_b)
      $fatal(1, "at %0t got %b %b, expected %b %b", $time, outputs_a, outputs_b, expected_a, expected_b);
  endtask
  initial begin
    #1 check(0, 0);
    if ({explicit_copy, implicit_copy, comb_copy, initialized_output, initialized_output_star} !== 5'b00111) $stop;
    initialized = 0;
    gate = 1;

    tick_a = 1;
    tick_b = 1;  // Writes of the current value are silent in both instances.
    #1 check(0, 0);
    tick_a = 0;
    tick_b = 0;
    next_a = 1;
    #1 tick_a = 1;
    #1 check(4'b1010, 0);
    if ({explicit_copy, implicit_copy, comb_copy, initialized_output, initialized_output_star} !== 5'b00011) $stop;
    initialized = 1;
    gate = 0;

    tick_a = 0;
    next_a = 0;
    #1 tick_a = 1;
    #1 check(4'b0101, 0);
    if ({explicit_copy, implicit_copy, comb_copy, initialized_output, initialized_output_star} !== 5'b11100) $stop;

    next_b = 1;
    tick_b = 1;
    #1 check(4'b0101, 4'b1010);
    tick_b = 0;
    next_b = 0;
    #1 tick_b = 1;
    #1 check(4'b0101, 4'b0101);
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
