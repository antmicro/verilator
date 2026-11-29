// DESCRIPTION: Solve both parent constraints on one shared field and preserve it on failure.
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

class Ticket;
  randc bit [2:0] value;
endclass

class Rack;
  rand Ticket item;
  bit [2:0] low_bound, high_bound;
  constraint limits { item.value inside {[low_bound:high_bound]}; }
endclass

class Grid;
  rand Rack shelves[2];
endclass

module t;
  task automatic exercise(string mode);
    automatic Grid grid = new;
    automatic Ticket first = new;
    automatic Ticket second = new;
    bit [2:0] saved_first, saved_second;
    bit [7:0] seen;
    int ok;
    foreach (grid.shelves[i]) grid.shelves[i] = new;
    grid.shelves[0].item = first;
    grid.shelves[1].item = mode == "distinct" ? second : first;
    grid.shelves[0].low_bound = 1;
    grid.shelves[0].high_bound = 4;
    grid.shelves[1].low_bound = mode == "conflict" ? 5 : 3;
    grid.shelves[1].high_bound = 6;
    first.value = 7;
    second.value = 0;
    for (int cycle = 0; cycle < 3; ++cycle) begin
      seen = 0;
      repeat (2) begin
        saved_first = first.value;
        saved_second = second.value;
        ok = grid.randomize();
        if (mode == "conflict") begin
          if (ok != 0 || first.value != saved_first || second.value != saved_second)
            $fatal(1,"Contradictory shared bounds returned %0d, values %0d and %0d",ok,first.value,second.value);
        end else begin
          if (ok != 1) $fatal(1,"Jointly satisfiable bounds failed");
          if (!(grid.shelves[0].item.value inside {[1:4]})
              || !(grid.shelves[1].item.value inside {[3:6]}))
            $fatal(1,"Active rack constraints disagree with values %0d and %0d",grid.shelves[0].item.value,grid.shelves[1].item.value);
          if (mode == "overlap") begin
            if (seen[first.value]) $fatal(1,"Repeated %0d before exhausting the intersection",first.value);
            seen[first.value] = 1;
          end
        end
      end
    end
  endtask

  initial begin
    exercise("distinct");
    exercise("overlap");
    exercise("conflict");
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
