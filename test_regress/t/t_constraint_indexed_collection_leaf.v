// DESCRIPTION: Select a nested random field through fixed arrays, dynamic arrays, and queues.
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

class Ticket;
  rand bit [3:0] value;
endclass

class Rack;
  rand Ticket item;
  function new();
    item = new;
  endfunction
endclass

class Grid;
  rand Rack fixed_racks[2];
  rand Rack dynamic_racks[];
  rand Rack queued_racks[$];
  int index;
  bit [3:0] expected_value;
  int kind;
  constraint pin_value {
    if (kind == 0) fixed_racks[index].item.value == expected_value;
    if (kind == 1) dynamic_racks[index].item.value == expected_value;
    if (kind == 2) queued_racks[index].item.value == expected_value;
  }
endclass

module t;
  task automatic exercise(string mode);
    automatic Grid grid = new;
    Rack rack;
    case (mode)
      "fixed": grid.kind = 0;
      "dynamic": grid.kind = 1;
      "queue": grid.kind = 2;
      default: $fatal(1, "Unknown mode");
    endcase
    grid.dynamic_racks = new[2];
    foreach (grid.fixed_racks[i]) begin
      grid.fixed_racks[i] = new;
      grid.dynamic_racks[i] = new;
      rack = new;
      grid.queued_racks.push_back(rack);
    end
    for (int step = 0; step < 8; ++step) begin
      grid.index = step % 2;
      grid.expected_value = 4'(step + 5);
      if (grid.randomize() != 1) $fatal(1, "Satisfiable member constraint failed");
      case (grid.kind)
        0: rack = grid.fixed_racks[grid.index];
        1: rack = grid.dynamic_racks[grid.index];
        2: rack = grid.queued_racks[grid.index];
      endcase
      if (rack.item.value != grid.expected_value)
        $fatal(1, "Selected field contains %0d, expected %0d", rack.item.value, grid.expected_value);
    end
  endtask

  initial begin
    exercise("fixed");
    exercise("dynamic");
    exercise("queue");
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
