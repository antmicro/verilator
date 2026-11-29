// DESCRIPTION: A constrained randc field keeps its cycle through aliased array elements.
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

class Ticket;
  randc bit [2:0] value;
  constraint legal {value inside {[1:4]};}
endclass

class Rack;
  rand Ticket slots[2];
endclass

module t;
  task automatic exercise(string mode);
    automatic Ticket item = new;
    automatic Rack rack = new;
    bit [7:0] seen;
    bit [2:0] previous;
    for (int cycle = 0; cycle < 3; ++cycle) begin
      seen = 0;
      for (int step = 0; step < 4; ++step) begin
        rack.slots[0] = null;
        rack.slots[1] = null;
        previous = item.value;
        if (rack.randomize() != 1 || item.value != previous) $fatal(1, "Detached item changed");
        if (mode == "index") begin
          rack.slots[step % 2] = item;
        end else if (mode == "aliases") begin
          rack.slots[0] = item;
          rack.slots[1] = item;
        end else if (mode == "direct") begin
          rack.slots[0] = item;
        end else $fatal(1, "Invalid test mode");
        if (mode == "direct" || step == 0) begin
          if (item.randomize() != 1) $fatal(1, "Child solve failed");
        end else if (rack.randomize() != 1) $fatal(1, "Array solve failed");
        if (!(item.value inside {[1:4]}) || seen[item.value])
          $fatal(1, "Cycle %0d step %0d repeated or out-of-domain value %0d", cycle, step, item.value);
        seen[item.value] = 1;
      end
      if (seen != 8'h1e) $fatal(1, "Incomplete child cycle");
    end
  endtask

  initial begin
    exercise("direct");
    exercise("index");
    exercise("aliases");
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
