// DESCRIPTION: Count shared-child callbacks on successful and failed solves.
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

class Observer;
  rand bit x;
  int pre_calls, post_calls;
  function void pre_randomize(); ++pre_calls; endfunction
  function void post_randomize(); ++post_calls; endfunction
endclass

class Ticket;
  rand bit value;
  Observer observer = new;
  int pre_calls, post_calls;
  function void pre_randomize();
    ++pre_calls;
    if (observer.randomize() != 1) $fatal(1, "Explicit randomization in callback failed");
  endfunction
  function void post_randomize(); ++post_calls; endfunction
endclass

class Rack;
  rand Ticket item;
  int pre_calls, post_calls;
  function void pre_randomize(); ++pre_calls; endfunction
  function void post_randomize(); ++post_calls; endfunction
endclass

class Grid;
  rand Rack shelves[2];
  rand bit tag;
endclass

module t;
  task automatic exercise(string mode);
    automatic Grid grid = new;
    automatic Ticket item = new;
    int pre_count, post_count, ok;
    foreach (grid.shelves[i]) begin
      grid.shelves[i] = new;
      grid.shelves[i].item = item;
    end
    repeat (3) begin
      if (mode == "ordinary") ok = grid.randomize();
      else if (mode == "inline") ok = grid.randomize() with {tag == 1;};
      else if (mode == "failed") ok = grid.randomize() with {tag == 0; tag == 1;};
      else $fatal(1, "Unknown mode");
      if (ok != int'(mode != "failed")) $fatal(1, "Unexpected solve result %0d", ok);
      ++pre_count;
      post_count += ok;
      if (item.pre_calls != pre_count || item.post_calls != post_count)
        $fatal(1, "Shared child callbacks %0d/%0d expected %0d/%0d", item.pre_calls, item.post_calls, pre_count, post_count);
      if (item.observer.pre_calls != pre_count || item.observer.post_calls != pre_count)
        $fatal(1, "Explicit callback solve received %0d/%0d callbacks", item.observer.pre_calls, item.observer.post_calls);
      foreach (grid.shelves[i]) begin
        if (grid.shelves[i].pre_calls != pre_count || grid.shelves[i].post_calls != post_count)
          $fatal(1, "Rack %0d callbacks %0d/%0d", i, grid.shelves[i].pre_calls, grid.shelves[i].post_calls);
      end
    end
  endtask

  initial begin
    exercise("ordinary");
    exercise("inline");
    exercise("failed");
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
