// DESCRIPTION: Verilator: Read each module instance's input through a local class
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

module worker(input bit requested, output bit observed);
  class observer;
    function bit sample();
      return requested;
    endfunction
  endclass

  initial begin
    observer obj;
    obj = new;
    #1 observed = obj.sample();
    #2 observed = obj.sample();
  end
endmodule

module t;
  bit a, b = 1;
  bit seen_a, seen_b;
  worker u_a(a, seen_a);
  worker u_b(b, seen_b);
  initial begin
    #2;
    if ({seen_a, seen_b} != 2'b01) $fatal;
    a = 1;
    b = 0;
    #2;
    if ({seen_a, seen_b} != 2'b10) $fatal;
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
