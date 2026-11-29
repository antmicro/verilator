// DESCRIPTION: A first known nonblocking write wakes an observer across an input port
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

typedef enum logic [31:0] {Zero, One} state_t;

module observer(input state_t value, initialized_value, input bit two_state, enabled,
                output bit decoded, output int changes, gated, initialized_changes, bit_changes);
  always @* decoded = value == One ? 0 : 1;
  always @(value) changes++;
  always @(value iff enabled) gated++;
  always @(initialized_value) initialized_changes++;
  always @(two_state) bit_changes++;
endmodule

module slice_observer(input logic [1:0] value, output int changes);
  always @(value) changes++;
endmodule

module t;
  bit clk, select_one, enabled, two_state, decoded;
  state_t value;
  state_t initialized_value = Zero;
  int changes, gated, initialized_changes, bit_changes;
  observer dut(.*);
  bit [3:0] data;
  logic [3:0] sample;
  int slice_changes;
  slice_observer slice_dut(.value(sample[3:2]), .changes(slice_changes));

  always @(posedge clk) begin
    sample <= data;
    if (select_one) begin
      value <= One;
      initialized_value <= One;
      two_state <= 1;
    end else begin
      value <= Zero;
      initialized_value <= Zero;
      two_state <= 0;
    end
  end

  task automatic check(int want_changes, want_gated, want_other);
    if (changes != want_changes || gated != want_gated
        || initialized_changes != want_other || bit_changes != want_other)
      $fatal(1, "at %0t counts %0d %0d %0d %0d", $time, changes, gated, initialized_changes, bit_changes);
  endtask

  initial begin
    #1;
    check(0, 0, 0);
    if (slice_changes != 0) $fatal(1, "slice startup");
    clk = 1;
    #0;
    check(0, 0, 0);
    #1;
    check(1, 0, 0);
    if (slice_changes != 1) $fatal(1, "first slice write");
    if (decoded !== 1) $fatal(1, "first decode");
    clk = 0;
    enabled = 1;
    data = 1;
    #1 clk = 1;
    #1;
    check(1, 0, 0);
    if (slice_changes != 1) $fatal(1, "stable slice");
    clk = 0;
    select_one = 1;
    data = 4;
    #1 clk = 1;
    #1;
    check(2, 1, 1);
    if (slice_changes != 2) $fatal(1, "changed slice");
    if (decoded !== 0) $fatal(1, "second decode");
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
