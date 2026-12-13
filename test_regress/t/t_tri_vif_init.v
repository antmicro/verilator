// DESCRIPTION: Verilator: Preserve virtual writes after direct interface initialization
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 Wilson Snyder
// SPDX-License-Identifier: CC0-1.0

interface pins;
  logic [3:0] data;
endinterface

class driver;
  virtual pins vif;
  task drive(int lane, bit value);
    vif.data[lane] <= value;
  endtask
endclass

module t;
  pins stored();
  pins wired_bus();
  driver d;
  bit enabled;
  assign wired_bus.data = enabled ? 4'b0011 : 'z;
  wire [3:0] observed = wired_bus.data;
  assign (pull0, pull1) observed = 4'b0101;
  wire [3:0] selected = stored.data;

  task automatic check(bit [3:0] want, bit [3:0] other);
    #1;
    if (selected !== want || d.vif.data !== want || observed !== other)
      $fatal(1, "stored=%b vif=%b wired=%b", selected, d.vif.data, observed);
  endtask

  initial begin
    d = new;
    d.vif = stored;
    stored.data = '1;
    enabled = 1;
    check(15, 3);
    d.drive(0, 0);
    check(14, 3);
    enabled = 0;
    d.drive(2, 0);
    check(10, 5);
    stored.data[1] = 0;
    check(8, 5);
    enabled = 1;
    d.drive(2, 1);
    check(12, 3);
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
