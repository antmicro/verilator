// DESCRIPTION: Verilator: Verilog Test module
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 Antmicro Ltd
// SPDX-License-Identifier: CC0-1.0

`timescale 1ns / 1ns

// 'always @*' with timing controls waits on the variables it reads
class Item;
  bit a, b, unrelated;
endclass

module t;
  bit clk;
  always #1 clk = ~clk;

  // Path without a timing control
  bit enable, request;
  always @(*) begin
    request = 0;
    if (enable) request = #1 1;
  end

  // Variable written by the process is not a trigger while the process runs
  bit en2, x, req2;
  int n2;
  always @(*) begin
    n2++;
    if (en2) #1 req2 = x;
  end

  // Identifier only in an event control is not in the sensitivity list
  bit d, q;
  int n3;
  always @(*) begin
    n3++;
    @(posedge clk) q = d;
  end

  int delay_ticks = 1;
  bit payload;
  time sampled_at;
  int sampled_delay;
  always @* #(delay_ticks) sampled_at = payload ? $time : 0;
  always @* #(delay_ticks) sampled_delay = delay_ticks;

  bit task_input, task_extra, task_output;
  int task_calls;
  task automatic sample(input bit value);
    #1 task_output = value ^ task_extra;
    task_calls++;
  endtask
  task automatic forward_sample(input bit value);
    sample(value);
  endtask
  always @* forward_sample(task_input);

  Item left = new;
  Item right = new;
  bit [2:0] members;
  time members_at;
  always @* begin
    #1 members = {left.a, left.b, right.a};
    members_at = $time;
  end

  event notification;
  bit saw_notification;
  always @* begin
    if (notification.triggered) saw_notification = 1;
    #1;
  end

  initial begin
    time expected_at;
    #2 enable = 1;
    x = 1;
    #2 if (!request) $stop;
    enable = 0;
    #1 if (request) $stop;

    en2 = 1;
    #2 en2 = 0;
    #2 if (n2 != 3 || !req2) $stop;

    d = 1;
    #10 if (n3 != 1 || !q) $stop;

    expected_at = $time + 1;
    payload = 1;
    #2;
    if (sampled_at != expected_at) $stop;
    delay_ticks = 2;
    #3;
    if (sampled_at != expected_at || sampled_delay != 2) $stop;
    payload = 0;
    #3 if (sampled_at != 0) $stop;

    // Only the actual argument contributes to @*; the callee suspends this process.
    task_input = 1;
    #3;
    if (task_calls != 1 || !task_output) $stop;
    task_extra = 1;
    #3;
    if (task_calls != 1 || !task_output) $stop;
    task_input = 0;
    #3;
    if (task_calls != 2 || !task_output) $stop;

    left.a = 1;
    #2 if (members != 3'b100) $stop;
    left.b = 1;
    #2 if (members != 3'b110) $stop;
    right.a = 1;
    #2 if (members != 3'b111) $stop;
    expected_at = members_at;
    left.unrelated = 1;
    #2 if (members_at != expected_at) $stop;
    left = new;
    #2 if (members != 3'b001) $stop;

    if (saw_notification) $stop;
    -> notification;
    #2 if (!saw_notification) $stop;

    $write("*-* All Finished *-*\n");
    $finish;
  end
endmodule
