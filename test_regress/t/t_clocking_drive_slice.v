// DESCRIPTION: Verilator: Preserve undriven bits of a clocking output
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 Wilson Snyder
// SPDX-License-Identifier: CC0-1.0

typedef struct packed {
  logic valid;
  logic [5:0] data;
  logic ready;
} response_t;

interface bus_if(input bit clk);
  response_t bus;
  clocking cb @(posedge clk);
    output response = bus;
  endclocking
  modport tb(clocking cb);
endinterface

class Driver;
  virtual bus_if.tb vif;
  task send();
    @(vif.cb);
    vif.cb.response.ready <= 1;
    @(vif.cb);
    vif.cb.response.ready <= 0;
    vif.cb.response.data[3:2] <= 2'b10;
    @(vif.cb);
    vif.cb.response <= 8'hff;
    vif.cb.response.data <= 0;
  endtask
endclass

module t;
  bit clk;
  always #5 clk = !clk;
  bus_if link(clk);
  Driver driver;
  logic [7:0] delayed;
  clocking cb @(posedge clk);
    output #2 delayed;
  endclocking
  initial begin
    driver = new;
    driver.vif = link;
    link.bus = 8'hea;
    delayed = 8'h12;
    fork
      driver.send();
      begin
        @(cb);
        cb.delayed[7:4] <= 4'hc;
      end
    join_none
    #6;
    if (link.bus !== 8'heb || delayed !== 8'h12) $stop;
    // A write during the skew must survive the pending drive of the high nibble.
    delayed[3:0] = 4'hb;
    #2;
    if (delayed !== 8'hcb) $stop;
    #8;
    if (link.bus !== 8'hf2) $stop;
    #10;
    if (link.bus !== 8'h81) $stop;
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
