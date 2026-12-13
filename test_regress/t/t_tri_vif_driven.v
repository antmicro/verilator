// DESCRIPTION: Verilator: Preserve driven values on public interface variables
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 Wilson Snyder
// SPDX-License-Identifier: CC0-1.0

interface pins_if;
  logic sample;
  logic [1:0] data;
  modport tb_port(output sample);
endinterface

class driver;
  virtual pins_if vif;

  task drive(bit val);
    vif.tb_port.sample = val;
    vif.data <= {val, ~val};
  endtask
endclass

module consumer(input logic trigger, input logic [1:0] data, output logic [2:0] seen);
  assign seen = {trigger, data};
endmodule

module t;
  pins_if pins();
  wire [2:0] seen;
  consumer c(pins.sample, pins.data, seen);
  driver d;

  initial begin
    d = new;
    d.vif = pins;
    d.drive(1);
    #1;
    if (seen !== 3'b110) $fatal(1, "got %b expected 110", seen);
    d.drive(0);
    #1;
    if (seen !== 3'b001) $fatal(1, "got %b expected 001", seen);
    $write("*-* All Finished *-*\n");
    $finish;
  end
endmodule
