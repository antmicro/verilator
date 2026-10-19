// DESCRIPTION: Verilator: Verilog Test module
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 Wilson Snyder
// SPDX-License-Identifier: CC0-1.0

interface random_if;
  bit [7:0] data;

  function automatic void drive(input bit [7:0] expected);
    bit [7:0] value;
    if (std::randomize(value) with { value == expected; } != 1) $stop;
    data = value;
  endfunction
endinterface

class Driver;
  virtual random_if vif;
  function new(virtual random_if vif);
    this.vif = vif;
  endfunction
  task run(input bit [7:0] expected);
    vif.drive(expected);
  endtask
endclass

module t;
  random_if bus();
  wire [7:0] observed = bus.data ^ 8'hff;
  initial begin
    Driver driver;
    driver = new(bus);
    driver.run(8'h35);
    #1;
    if (observed != 8'hca) $stop;
    driver.run(8'h97);
    #1;
    if (observed != 8'h68) $stop;
    $write("*-* All Finished *-*\n");
    $finish;
  end
endmodule
