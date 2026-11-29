// DESCRIPTION: First known writes to four-state storage trigger value-change observers
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

module watcher (
    input bit tick,
    input bit [3:0] data,
    output bit [31:0] blocking_count, nba_count, initialized_count, bit_count, gated_count,
    output bit [3:0] decoded
);
  logic [3:0] blocking_value, nba_value;
  logic [3:0] initialized = 0;
  bit [3:0] two_state;

  always @(posedge tick) begin
    blocking_value = data;
    nba_value <= data;
    initialized <= data;
    two_state <= data;
  end

  always @(blocking_value) blocking_count++;
  always @(nba_value) nba_count++;
  always @(nba_value iff tick && !data[0]) gated_count++;
  always @(initialized) initialized_count++;
  always @(two_state) bit_count++;
  always @* decoded = ~nba_value;
endmodule

module mixed_writer(input bit clk, reset, input logic [1:0] data,
                    output int immediate, deferred, output bit decoded);
  logic a, b;
  always @(posedge clk) begin
    if (reset) begin
      a = 0;
      b <= 0;
    end else begin
      a = data == 2'b01;
      b <= data == 2'b01;
    end
  end
  always @(a) immediate++;
  always @(b) deferred++;
  always @(a or b) decoded = !(a || b);
endmodule

module t;
  bit [6:0] lhs, rhs;
  bit other, diff_seen, less_seen, invert_seen, copy_seen, storage_seen;
  wire [6:0] first = lhs;
  wire [6:0] copied = first;
  wire [6:0] difference = lhs - rhs;
  wire [6:0] inverted = ~lhs;
  wire less = lhs < rhs;
  always @(copied[3:1] or other) copy_seen = (copied[3:1] == 0) && !other;
  always @(lhs[3:1] or other) storage_seen = (lhs[3:1] == 0) && !other;
  always @(difference or other) diff_seen = (difference == 0) && !other;
  always @(less or other) less_seen = !less && !other;
  always @(inverted or other) invert_seen = (&inverted) && !other;
  initial begin
    #1;
    if (!diff_seen || !less_seen || !invert_seen || !copy_seen || storage_seen) $stop;
    lhs = 4;
    rhs = 7;
    #1;
    if (diff_seen || less_seen || invert_seen || copy_seen || storage_seen) $stop;
    other = 1;
    lhs = 0;
    rhs = 0;
    #1;
    if (diff_seen || less_seen || invert_seen || copy_seen || storage_seen) $stop;
  end

  localparam int InitialEvents[4] = '{0, 1, 1, 2};
  localparam int SampledEvents[4] = '{0, 0, 1, 2};
  bit startup_done, startup_clk;
  bit [1:0] startup_op;
  logic [16:0] initial_word, sampled_word, conditional_word;
  int initial_events, sampled_events, conditional_events;

  int predicate_calls;
  function automatic bit select_zero(input bit value);
    ++predicate_calls;
    return value;
  endfunction

  always @(initial_word[8:2]) ++initial_events;
  always @(sampled_word[8:2]) ++sampled_events;
  always @(conditional_word[8:2]) ++conditional_events;
  always @(posedge startup_clk) begin
    conditional_word <= select_zero(startup_op[1]) ? 17'd0 : 'x;
    case (startup_op)
      0: sampled_word <= 'x;
      1: sampled_word <= sampled_word;
      2: sampled_word <= '0;
      3: sampled_word <= 17'h100;
    endcase
  end
  initial begin
    #3 initial_word <= '0;
    #2 initial_word <= '0;
    #2 initial_word <= 17'h100;
  end
  initial begin
    for (int op = 0; op < 4; ++op) begin
      startup_op = 2'(op);
      #1 startup_clk = 1;
      #1 startup_clk = 0;
      if (sampled_events != SampledEvents[op]) $stop;
      if (predicate_calls != op + 1) $stop;
      if (conditional_events != int'(op >= 2)) $stop;
      if (initial_events != InitialEvents[op]) $stop;
    end
    startup_done = 1;
  end
  bit [1:0] tick;
  bit [3:0] data;
  wire [31:0] blocking_count[2], nba_count[2], initialized_count[2], bit_count[2];
  wire [31:0] gated_count[2];
  wire [3:0] decoded[2];
  for (genvar i = 0; i < 2; i++) begin : watches
    watcher w (tick[i], data, blocking_count[i], nba_count[i],
               initialized_count[i], bit_count[i], gated_count[i], decoded[i]);
  end

  bit [1:0] clocks, resets;
  logic [1:0] payload;
  wire [1:0] decode;
  wire [31:0] immediate[2], deferred[2];
  for (genvar i=0; i<2; ++i) begin : mixed
    mixed_writer m(clocks[i], resets[i], payload, immediate[i], deferred[i], decode[i]);
  end

  task automatic check(input int i, events, changes, enabled, input bit [3:0] expected);
    if (blocking_count[i] != events || nba_count[i] != events
        || initialized_count[i] != changes || bit_count[i] != changes
        || gated_count[i] != enabled || decoded[i] !== expected)
      $fatal(1, "instance %0d at %0t counts %0d %0d %0d %0d gated %0d decoded %h", i, $time,
             blocking_count[i], nba_count[i], initialized_count[i], bit_count[i], gated_count[i], decoded[i]);
  endtask

  initial begin
    #1;
    check(0, 0, 0, 0, 0);
    check(1, 0, 0, 0, 0);
    tick[0] = 1;
    #0;
    if (blocking_count[0] != 1 || nba_count[0] != 0) $fatal(1, "blocking / NBA regions");
    #1;
    check(0, 1, 0, 1, 15);
    check(1, 0, 0, 0, 0);
    tick = 0;
    #1 tick = 1;
    #1 check(0, 1, 0, 1, 15);
    tick = 0;
    data = 3;
    #1 tick = 3;
    #1;
    check(0, 2, 1, 1, 12);
    check(1, 1, 1, 0, 12);
    tick = 0;
    data = 0;
    #1 tick = 3;
    #1;
    check(0, 3, 2, 2, 15);
    check(1, 2, 2, 1, 15);
    // The first instance resets before an ordinary update. The second
    // starts with an ordinary write and later resets to its existing value.
    resets = 1;
    payload = 2'b01;
    #1 clocks = 3;
    #0;
    if (immediate[0] != 1 || immediate[1] != 1 || deferred[0] != 0 || deferred[1] != 0) $stop;
    #1;
    if (deferred[0] != 1 || deferred[1] != 1 || decode !== 2'b01) $stop;
    clocks = 0;
    resets = 0;
    payload = 0;
    #1 clocks = 3;
    #1;
    if (immediate[0] != 1 || deferred[0] != 1 || immediate[1] != 2 || deferred[1] != 2) $stop;
    clocks = 0;
    resets = 3;
    #1 clocks = 3;
    #1;
    if (immediate[0] != 1 || deferred[0] != 1 || immediate[1] != 2 || deferred[1] != 2) $stop;
    wait (startup_done);
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
