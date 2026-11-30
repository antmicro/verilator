// DESCRIPTION: Verilator: Event control for an untimed always @* monitor
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 Antmicro Ltd
// SPDX-License-Identifier: CC0-1.0

`timescale 1ns/1ns

module sense_monitor(inout wire sense, output bit saw_fall, output bit task_saw_fall);
  always @* begin
    if (!sense && $time > 0 && $time != 5) $fatal(1, "Unexpected monitor execution at %0t", $time);
    saw_fall = !sense && $time == 5;
  end

  task automatic sample(input bit value);
    if (!value && $time > 0 && $time != 5) $fatal(1, "Unexpected task execution at %0t", $time);
    task_saw_fall = !value && $time == 5;
  endtask
  always @* sample(sense);
endmodule

module t;
  bit a, b;
  wire sense = a & b;
  wire saw_fall, task_saw_fall;
  sense_monitor mon(sense, saw_fall, task_saw_fall);

  initial begin
    #1 a = 1;
    #1 a = 0;
    #1 b = 1;
    #1 a = 1;  // sense rises
    #1 a = 0;  // sole transition to zero after initialization
    #1 b = 0;
    #1;
    if (!saw_fall || !task_saw_fall) $stop;
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
