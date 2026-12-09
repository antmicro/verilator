// DESCRIPTION: Verilator: Idle polling with packed constants and empty branches
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 Wilson Snyder
// SPDX-License-Identifier: CC0-1.0

module t;
  timeunit 1ns;
  timeprecision 1ns;

  localparam logic [63:0] IDLE = 64'hfedc_ba98_7654_3210;
  bit [63:0] mode = 64'ha000_0000_0000_0001;
  wire enabled = mode[63:60] != 4'ha;
  logic [63:0] word_state, folded;
  logic signed [11:0] status;
  int samples, ticks;
  time last_restore;

  // The writer disturbs one high bit at 1051. Record the first tick that restores it.
  initial begin
    #1052;
    wait (word_state == IDLE);
    last_restore = $time;
  end

  always begin
    if (mode[63:60] != 4'ha) begin
      ++word_state;
      ++status;
    end else begin
      word_state = IDLE;
      status = -12'sd3;
    end
    #10;
  end

  // Folding an if/else into a conditional assignment preserves the idle store.
  always begin
    folded = enabled ? folded + 1 : IDLE;
    #10;
  end

  // When disabled, this poll only waits for its next sampling instant.
  always begin
    if (enabled) ++samples;
    #13;
  end

  // A repeated read-modify-write has a visible effect on every tick.
  always begin
    if (!enabled) ++ticks;
    else ticks = ticks + 2;
    #170;
  end

  initial begin
    #1001;
    if (word_state != IDLE || folded != IDLE || status != -3 || samples != 0 || ticks != 6)
      $fatal(1, "wrong initial idle state");
    word_state = IDLE ^ (64'h1 << 60);
    status = 13;
    #8;
    if (word_state == IDLE || status != 13) $fatal(1, "early restore");
    #2;
    if (word_state != IDLE || status != -3) $fatal(1, "missed restore");
    mode = 64'h3000_0000_0000_0001;
    #2;
    mode = 64'ha000_0000_0000_0001;
    #2;
    if (samples != 0) $fatal(1, "sampled an off-grid pulse");
    mode = 64'h3000_0000_0000_0001;
    #14;
    if (word_state != IDLE + 1 || folded != IDLE + 1 || status != -2 || samples != 1 || ticks != 8)
      $fatal(1, "wrong active state");
    mode = 64'ha000_0000_0000_0001;
    #22;
    word_state = IDLE ^ (64'h1 << 60);
    #100;
    if (last_restore != 1060) $fatal(1, "word restored at %0d", last_restore);
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
