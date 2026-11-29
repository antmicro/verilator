// DESCRIPTION: Apply scalar child constraints when only the containing array is randomized.
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

class Ticket;
  rand bit [3:0] value;
  bit [3:0] expected;
  constraint legal {value == expected;}
endclass

class Rack;
  rand Ticket item;
endclass

class Grid;
  rand Rack shelves[2];
endclass

module t;
  initial begin
    automatic Grid grid = new;
    automatic Ticket a = new;
    automatic Ticket b = new;
    foreach (grid.shelves[i]) grid.shelves[i] = new;
    grid.shelves[0].item = a;
    grid.shelves[1].item = b;
    for (int step = 1; step <= 3; ++step) begin
      a.expected = 4'(step);
      b.expected = 4'(step + 5);
      if (grid.randomize() != 1) $fatal(1, "Grid randomization failed");
      if (a.value != a.expected || b.value != b.expected)
        $fatal(1, "Got values %0d, %0d; expected %0d, %0d", a.value, b.value, a.expected, b.expected);
    end
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
