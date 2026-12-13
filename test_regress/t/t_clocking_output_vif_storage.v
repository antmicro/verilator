// DESCRIPTION: Verilator: Preserve direct writes to a clocking output
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

typedef struct packed {
  logic p;
  logic n;
} pair_t;

interface pair_if(input logic clk);
  pair_t value;
  bit drive;
  wire pair_t pins = drive ? value : 'z;
  clocking cb @(posedge clk);
    output value;
  endclocking
endinterface

class Driver;
  virtual pair_if vif;
  task reset();
    vif.value.p <= 0;
    vif.value.n <= 1;
  endtask
  task send();
    vif.cb.value <= 2'b10;
  endtask
endclass

module receiver(input pair_t incoming, output pair_t observed);
  assign observed = incoming;
endmodule

module t;
  bit clk;
  always #5 clk = !clk;
  pair_if bus(clk);
  wire pair_t observed;
  receiver r(bus.pins, observed);
  Driver d = new;
  initial begin
    d.vif = bus;
    d.vif.drive = 1;
    #1 d.reset();
    #1 if (observed !== 2'b01) $stop;
    // An idle clocking block must preserve the direct write.
    @(negedge clk);
    if (observed !== 2'b01) $stop;
    d.send();
    @(negedge clk);
    if (observed !== 2'b10) $stop;
    d.reset();
    @(negedge clk);
    if (observed !== 2'b01) $stop;
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
