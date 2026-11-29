// DESCRIPTION: Randomize aliased array elements and run each child callback once.
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

class Ticket;
  randc bit [2:0] value;
  constraint legal {value inside {[1:4]};}
  int pre_calls, post_calls;
  bit [2:0] observed;
  function void pre_randomize();
    ++pre_calls;
  endfunction
  function void post_randomize();
    ++post_calls;
    observed = value;
  endfunction
endclass

class Rack;
  rand Ticket slots[2];
  int pre_calls, post_calls;
  function void pre_randomize();
    ++pre_calls;
  endfunction
  function void post_randomize();
    ++post_calls;
  endfunction
endclass

class Grid;
  rand Rack shelves[1];
endclass

module t;
  task automatic exercise(string mode);
    automatic Grid grid = new;
    automatic Rack rack = new;
    automatic Ticket item = new;
    int expected;
    grid.shelves[0] = rack;
    if (mode == "single") rack.slots[0] = item;
    else if (mode == "aliases") begin
      rack.slots[0] = item;
      rack.slots[1] = item;
    end else if (mode != "null") $fatal(1, "Unexpected test mode");
    for (int step = 1; step <= 4; ++step) begin
      if (grid.randomize() != 1) $fatal(1, "Grid solve failed");
      expected = mode == "null" ? 0 : step;
      if (rack.pre_calls != step || rack.post_calls != step ||
          item.pre_calls != expected || item.post_calls != expected)
        $fatal(1, "Step %0d callback counts rack=%0d/%0d item=%0d/%0d expected item=%0d",
               step, rack.pre_calls, rack.post_calls, item.pre_calls, item.post_calls, expected);
      if (expected != 0 && (!(item.value inside {[1:4]}) || item.observed != item.value))
        $fatal(1, "Child callback saw %0d, final value %0d", item.observed, item.value);
    end
  endtask

  initial begin
    exercise("single");
    exercise("aliases");
    exercise("null");
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
