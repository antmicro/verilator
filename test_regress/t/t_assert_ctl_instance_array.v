// DESCRIPTION: Verilator: Scoped assertion control for instance arrays
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

interface monitor(input bit clk);
  int first_count;
  int second_count;
  first_check: assert property (@(posedge clk) 1'b0) else first_count++;
  second_check: assert property (@(posedge clk) 1'b0) else second_count++;
endinterface

module t;
  localparam int Last = -1;
  localparam longint First = longint'(Last) - 64'sd1;
  bit clk;
  monitor down[5:4](clk);
  monitor up[-2:Last](clk);
  monitor sibling(clk);
  task automatic tick;
    #1 clk = 1;
    #1 clk = 0;
  endtask

  initial begin
    $assertkill(0, t.down, t.up[First].first_check);
    tick();
    if (down[5].first_count != 0 || down[4].second_count != 0) $stop;
    if (up[-2].first_count != 0 || up[-2].second_count != 1 || up[-1].first_count != 1) $stop;
    if (sibling.first_count != 1) $stop;

    $asserton(0, t.down[4], t.up[Last - 1].first_check);
    $assertoff(0, t.up[Last]);
    tick();
    if (down[5].first_count != 0 || down[4].first_count != 1 || down[4].second_count != 1) $stop;
    if (up[-2].first_count != 1 || up[-2].second_count != 2 || up[-1].first_count != 1) $stop;

    $asserton(0, t.down[5].second_check, t.up);
    tick();
    if (down[5].first_count != 0 || down[5].second_count != 1 || down[4].first_count != 2) $stop;
    if (up[-2].first_count != 2 || up[-1].first_count != 2 || sibling.first_count != 3) $stop;
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
