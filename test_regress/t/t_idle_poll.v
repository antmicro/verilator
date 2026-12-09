// DESCRIPTION: Verilator: Fixed-period idle polling across NBA updates
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 Wilson Snyder
// SPDX-License-Identifier: CC0-1.0

module t;
  timeunit 1fs;
  timeprecision 1fs;

  bit power_down = 1;
  bit drive_pd = 1;
  bit out_clk, armed;
  int rises;
  time last_rise;

  // Drive through the NBA region, including for the exact-tick test.
  always @(drive_pd) power_down <= drive_pd;

  always begin
    if (power_down) begin
      out_clk = 0;
      armed = 1;
`ifdef EVENT_WAIT
      begin
        time origin, offset;
        origin = $time;
        #1ps;
        while (power_down) begin
          wait (!power_down);
          offset = ($time - origin) % 1000;
          if (offset != 0) #(1000 - offset);
        end
      end
`else
      #1ps;
`endif
    end else begin
      out_clk = armed;
      armed = 0;
      #1ps;
    end
  end

  always @(posedge out_clk) begin
    ++rises;
    last_rise = $time;
    $display("RISE %0d fs", $time);
  end

  initial begin
    int unsigned hold_ns;
    time origin;
    if (!$value$plusargs("hold_ns=%d", hold_ns)) hold_ns = 20000;
    #(hold_ns * 64'd1000000);
    origin = $time;
    // A short release entirely between ticks must be missed.
    #100fs; drive_pd = 0;
    #800fs; drive_pd = 1;
    #200fs;
    if (rises != 0) $fatal(1, "sampled an off-grid pulse");

    // A sustained release at +1.1 ps must be sampled at +2 ps.
    drive_pd = 0;
    #1ps;
    if (rises != 1 || last_rise != origin + 2000)
      $fatal(1, "off-grid release sampled at %0d", last_rise);
    drive_pd = 1;
    #1ps;
    if (!armed || out_clk) $fatal(1, "power-down did not rearm PLL");

    if ($test$plusargs("boundary")) begin
      // At +5 ps the timer runs in Active before power_down updates in NBA.
      #1900fs; drive_pd = 0;
      #1100fs;
      if (rises != 2 || last_rise != origin + 6000)
        $fatal(1, "NBA release on tick: expected %0d got %0d", origin + 6000, last_rise);
    end
    $display("PASS rises=%0d end=%0d fs", rises, $time);
    $finish;
  end
endmodule
