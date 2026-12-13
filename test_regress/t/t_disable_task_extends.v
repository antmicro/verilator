// DESCRIPTION: Verilator: Disable a local task in a subclass of a parameterized class
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 Wilson Snyder
// SPDX-License-Identifier: CC0-1.0

package pkg;
  class Base #(type T = int);
    T count;
  endclass

  class Driver extends Base #(int);
    bit ready;

    task transact();
      fork
        begin
          #5;
          if (!ready) disable receive_data;
        end
        receive_data();
      join
    endtask

    task receive_data();
      wait (ready);
      count++;
      if (ready) return;
      count++;
    endtask
  endclass
endpackage

module t;
  pkg::Driver driver;

  initial begin
    driver = new;
    driver.transact();
    if ($time != 5 || driver.count != 0) $stop;
    // The disabled call must stay dead and a fresh call must still work.
    driver.ready = 1;
    driver.transact();
    if ($time != 10 || driver.count != 1) $stop;
    $display("*-* All Finished *-*");
    $finish;
  end

  initial begin
    #20;
    $fatal(1, "The disabled task did not release its caller");
  end
endmodule
