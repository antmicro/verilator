// DESCRIPTION: Verilator: Verilog Test module
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 Wilson Snyder
// SPDX-License-Identifier: CC0-1.0

// verilog_format: off
`define stop $stop
`define checkd(gotv,expv) do if ((gotv) !== (expv)) begin $write("%%Error: %s:%0d:  got=%0d exp=%0d\n", `__FILE__,`__LINE__, (gotv), (expv)); `stop; end while(0);
// verilog_format: on

// A named property clocked by its enclosing always must sample once per edge,
// advancing $past and running each enabled pass or failure action once.
module t;
  bit clk;
  bit data;
  bit enabled;
  bit next_enable;
  int passes;
  int failures;

  bit [3:0] lane_data, lane_enable, next_lanes;
  int lane_pass[4], lane_fail[4];
  int index;

  always @(posedge clk) lane_enable <= next_lanes;
  always @(posedge clk) begin
    for (index = 0; index < 4; ++index) begin
      automatic int lane = index;
      check_lane: assert property (@(posedge clk) disable iff (!lane_enable[lane])
                                   lane_data[lane] == $past(lane_data[const'(index)]))
        lane_pass[lane]++;
      else lane_fail[lane]++;
    end
  end

  task automatic check_lanes();
    bit [3:0] previous = '0;
    int passes[4], failures[4];
    for (int step = 0; step < 32; ++step) begin
      lane_data = 4'(step ^ (step >> 1));
      next_lanes = 4'(step ^ (step >> 2));
      tick(0);
      for (int lane = 0; lane < 4; ++lane) begin
        if (next_lanes[lane]) begin
          if (lane_data[lane] == previous[lane]) ++passes[lane];
          else ++failures[lane];
        end
        `checkd(lane_pass[lane], passes[lane]);
        `checkd(lane_fail[lane], failures[lane]);
      end
      previous = lane_data;
    end
  endtask

  always @(posedge clk) enabled <= next_enable;

  property stable_data;
    @(posedge clk) disable iff (!enabled) data == $past(
        data
    );
  endproperty
  always @(posedge clk) begin
    assert property (stable_data) passes++;
    else failures++;
  end
  task tick(bit next_data);
    data = next_data;
    #1 clk = 1;
    #1 clk = 0;
  endtask
  initial begin
    tick(0);
    next_enable = 1;
    tick(0);
    tick(1);
    tick(1);
    tick(0);
    tick(1);
    next_enable = 0;
    tick(0);
    `checkd(passes, 2);
    `checkd(failures, 3);
    check_lanes();
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
