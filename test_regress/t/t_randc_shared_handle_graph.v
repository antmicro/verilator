// DESCRIPTION: Randomize a shared child once across distinct parent handles.
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

class Ticket;
  randc bit [1:0] value;
  int pre_calls, post_calls;
  function void pre_randomize();
    ++pre_calls;
  endfunction
  function void post_randomize();
    ++post_calls;
  endfunction
endclass

class Rack;
  rand Ticket item;
endclass

class Grid;
  rand Rack shelves[2];
endclass

module t;
  task automatic exercise(string mode);
    automatic Grid grid = new;
    automatic Ticket item = new;
    automatic Ticket second = new;
    bit [3:0] seen, other_seen;
    int pre_calls, post_calls;
    foreach (grid.shelves[i]) grid.shelves[i] = new;
    grid.shelves[0].item = item;
    if (mode == "shared") grid.shelves[1].item = item;
    else if (mode == "distinct") grid.shelves[1].item = second;
    else if (mode != "single") $fatal(1, "Unexpected test mode");
    for (int cycle = 0; cycle < 3; ++cycle) begin
      seen = 0;
      other_seen = 0;
      repeat (4) begin
        pre_calls = item.pre_calls;
        post_calls = item.post_calls;
        if (grid.randomize() != 1) $fatal(1, "Outer solve failed");
        if (seen[item.value]) $fatal(1, "Shared child repeated %0d before completing its cycle", item.value);
        if (item.pre_calls != pre_calls + 1 || item.post_calls != post_calls + 1)
          $fatal(1, "Expected one callback pair, got %0d/%0d", item.pre_calls - pre_calls, item.post_calls - post_calls);
        seen[item.value] = 1;
        if (mode == "distinct") begin
          if (other_seen[second.value]) $fatal(1, "Independent child repeated %0d", second.value);
          other_seen[second.value] = 1;
        end
      end
      if (seen != '1 || (mode == "distinct" && other_seen != '1)) $fatal(1, "Incomplete cycle");
    end
  endtask

  initial begin
    exercise("single");
    exercise("distinct");
    exercise("shared");
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
