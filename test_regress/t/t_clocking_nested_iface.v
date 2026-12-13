// DESCRIPTION: Verilator: Sample clocking inputs through a nested interface
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 Wilson Snyder
// SPDX-License-Identifier: CC0-1.0

interface channel_if #(parameter int Width = 8) (input bit clk);
  logic [Width-1:0] data;
  clocking cb @(posedge clk);
    input data;
  endclocking
endinterface

interface bus_if(input bit clk);
  channel_if #(4) cmd(clk);
  channel_if #(8) payload(clk);
endinterface

class Monitor;
  virtual bus_if vif;

  task check(input logic [3:0] cmd, input logic [7:0] payload);
    @(vif.cmd.cb);
    #1;  // Let both clocking blocks sample before checking either one.
    if (vif.cmd.cb.data !== cmd) $stop;
    if (vif.payload.cb.data !== payload) $stop;
  endtask
endclass

module t;
  bit clk;
  always #5 clk = !clk;
  bus_if bus(clk);
  Monitor monitor;

  initial begin
    monitor = new;
    monitor.vif = bus;
    bus.cmd.data = 4'ha;
    bus.payload.data = 8'h35;
    monitor.check(4'ha, 8'h35);
    @(negedge clk);
    bus.cmd.data = 4'h5;
    bus.payload.data = 8'hca;
    monitor.check(4'h5, 8'hca);
    $display("*-* All Finished *-*");
    $finish;
  end

  initial #30 $stop;
endmodule
