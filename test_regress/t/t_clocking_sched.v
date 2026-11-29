// DESCRIPTION: Verilator: Verilog Test module
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2022 Antmicro Ltd
// SPDX-License-Identifier: CC0-1.0

module t (/*AUTOARG*/
  // Inputs
  clk
  );
  input clk;
  int cyc = 0;

  // x and y have separate observers. Both changes must occur at the same time,
  // but their observers can run in either order within that time slot.
  bit [1:0] reported;
  logic [1:0] sampled_xy;
  time change_time;

  task automatic report_xy(input bit is_y, input logic value);
    if (reported[is_y] || ((|reported) && change_time != $time))
      $fatal(1, "Unpaired clocking-block change at %0t", $time);
    change_time = $time;
    sampled_xy[is_y] = value;
    reported[is_y] = 1;
    if (&reported) begin
      $display("[%0t] x<=%b", $time, sampled_xy[0]);
      $display("[%0t] y=%b", $time, sampled_xy[1]);
      reported = '0;
    end
  endtask

  always @(negedge clk) begin  // negedge so there is nothing after $finish
     cyc <= cyc + 1;
     if (cyc == 2) begin
        if (|reported) $fatal(1, "Unpaired final clocking-block change");
        $write("*-* All Finished *-*\n");
        $finish;
     end
  end

  logic genclk = 0, a = 0, b = 1, c = 0, x = 0, y, z = 0;
  always @(edge clk) genclk = clk;
  always @(posedge genclk) $display("[%0t] posedge", $time);

  // Clocking block
  clocking cb @(posedge genclk);
    input #0 a, y;
    input #1step b;
    output #0 x;
`ifdef VERILATOR_TIMING
    output #2 z;
`endif
  endclocking

  // Print after Observed
  always @(posedge genclk) a = ~a;
  always @cb $display("[%0t] cb.a=%b", $time, cb.a);
  always @cb $display("[%0t] cb.b=%b", $time, cb.b);
  always @cb.y $display("[%0t] cb.y=%b", $time, cb.y);

  // Retrigger everything after Observed
  always @cb.a b = x;
  always @b begin
    $display("[%0t] b=%b", $time, b);
    if (b == 0) genclk = ~genclk;
  end

  // Do an NBA
  always @(posedge genclk) c <= ~c;
  always @c begin
    $display("[%0t] c<=%b", $time, c);
  end

  // Print after Re-NBA
  always @(posedge genclk) cb.x <= ~x;
  always @x report_xy(1'b0, x);

  // Retrigger everything after Re-NBA
  always @x y = x;
  always @y begin
    report_xy(1'b1, y);
    if (y == 1) genclk = ~genclk;
  end

`ifdef VERILATOR_TIMING
  // Print after delay and Re-NBA
  always @(posedge genclk) cb.z <= ~z;
  always @z $display("[%0t] z<=%b", $time, z);
`endif

  // Print in Postponed
  always @(posedge genclk) $strobe("[%0t] %b %b %b %b %b %b", $time, a, b, c, x, y, z);
endmodule;
