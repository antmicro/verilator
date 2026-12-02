// DESCRIPTION: Verilator: Verilog Test module
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 Antmicro
// SPDX-License-Identifier: CC0-1.0

module leaf(input bit clk);
  int hit, other;
  watched: assert property (@(posedge clk) 1) ++hit;
  sibling: assert property (@(posedge clk) 1) ++other;
endmodule

module branch(input bit clk);
  leaf u(clk);
endmodule

module delayed(input bit clk, start);
  int fails;
  pending: assert property (@(posedge clk) start |=> 0) else ++fails;
endmodule

module t;
  bit clk;
  branch a(clk), b(clk);
  int immediate_count;
  bit start;
  delayed d(clk, start);
  task automatic tick;
    #1 clk = 1;
    #1 clk = 0;
    #1;
  endtask
  initial begin
    $assertoff(0, a.u.watched);
    tick();
    if (a.u.hit != 0 || a.u.other != 1 || b.u.hit != 1) $stop;
    $asserton(0, a.u.watched);
    tick();
    if (a.u.hit != 1 || a.u.other != 2 || b.u.hit != 2) $stop;
    $assertoff;
    $asserton(0, b.u.sibling);
    tick();
    if (a.u.hit != 1 || b.u.hit != 2 || b.u.other != 3) $stop;
    $asserton;
    $assertoff(0, a.u.watched, b.u.sibling);
    // A global change for immediate assertions leaves concurrent overrides intact.
    $assertcontrol(4, 2, 1);
    tick();
    if (a.u.hit != 1 || a.u.other != 3 || b.u.hit != 3 || b.u.other != 3) $stop;
    $asserton;
    tick();
    if (a.u.hit != 2 || a.u.other != 4 || b.u.hit != 4 || b.u.other != 4) $stop;
    $assertcontrol(1, 1, 1);
    $assertoff(0, a.u.sibling);
    tick();
    if (a.u.other != 5) $stop;
    $assertcontrol(2, 1, 1);
    start = 1;
    tick();
    $assertoff(0, d.pending);
    start = 0;
    tick();
    if (d.fails != 1) $stop;
    start = 1;
    tick();
    tick();
    if (d.fails != 1) $stop;
    $assertoff(0, local_check);
    local_check: assert (1) ++immediate_count;
    if (immediate_count != 0) $stop;
    $write("*-* All Finished *-*\n");
    $finish;
  end
endmodule
