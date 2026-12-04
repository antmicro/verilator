// DESCRIPTION: Verilator: Verilog Test module
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 Antmicro
// SPDX-License-Identifier: CC0-1.0

class Request;
  rand int from_local, from_field, from_cond, from_arg;
  int row;
  int grid[2];

  function int select_row(int index);
    return index;
  endfunction

  task draw();
    int grid[2] = '{518, -742};
    int row;
    for (row = 0; row < 2; ++row) begin
      this.row = 1 - row;
      if (this.randomize() with {
        from_local == local::grid[local::row];
        from_field == local::grid[row];
        from_cond == local::grid[local::row == 0 ? row : local::row];
        from_arg == local::grid[local::select_row(local::row)];
      } != 1) $stop;
      if (from_local != grid[row]) $stop;
      if (from_field != grid[this.row]) $stop;
      if (from_cond != grid[row == 0 ? this.row : row]) $stop;
      if (from_arg != grid[row]) $stop;
    end
  endtask
endclass

module t;
  initial begin
    Request req;
    req = new;
    req.draw();
    $write("*-* All Finished *-*\n");
    $finish;
  end
endmodule
