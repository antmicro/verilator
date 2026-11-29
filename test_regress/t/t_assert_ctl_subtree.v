// DESCRIPTION: Verilator: SystemVerilog test module
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

module leaf(input bit clk, start, long_start);
  int samples, failures, long_failures;
  class marker;
    bit hit;
  endclass
  // Instance selection also controls unnamed assertions.
  assert property (@(posedge clk) 1) ++samples;
  pending: assert property (@(posedge clk) start |=> 0) else ++failures;
  assert property (@(posedge clk) long_start |-> ##12 0) else ++long_failures;
  if (1) begin : nested
    int hits;
    watched: assert property (@(posedge clk) 1) ++hits;
  end
endmodule

module branch(input bit clk, start, long_start);
  int samples;
  covergroup samples_cg @(posedge clk);
    coverpoint samples;
  endgroup
  samples_cg cg = new;
  assert property (@(posedge clk) 1) ++samples;
  leaf child(clk, start, long_start);
endmodule

module controller;
  task automatic kill_a;
    $assertkill(0, $root.t.a);
  endtask
endmodule

module t;
  controller control();
  bit clk, start, long_start;
  branch a(clk, start, long_start), b(clk, start, long_start);

  task automatic tick;
    #1 clk = 1;
    #1 clk = 0;
  endtask

  initial begin
    $assertoff(0, a.child.nested.watched);
    start = 1;
    tick();
    if (a.child.nested.hits != 0 || b.child.nested.hits != 1) $stop;
    $asserton(0, a.child.nested.watched);
    // Kill an attempt in a descendant and start a fresh attempt on the next edge.
    #1;
    control.kill_a();
    $asserton(0, t.a);
    clk = 1;
    #1 clk = 0;
    if (a.child.failures != 0 || b.child.failures != 1) $stop;
    start = 0;
    tick();
    if (a.child.failures != 1 || b.child.failures != 2) $stop;
    $assertoff(1, a);
    tick();
    if (a.samples != 3 || a.child.samples != 4 || b.samples != 4) $stop;
    $assertkill(0, a, b.child);
    tick();
    if (a.samples != 3 || a.child.samples != 4 || b.samples != 5 || b.child.samples != 4) $stop;
    $asserton(0, a);
    tick();
    if (a.samples != 4 || a.child.samples != 5 || b.child.samples != 4) $stop;
    $asserton;
    tick();
    if (b.child.samples != 5) $stop;
    // A locked concurrent assertion cannot be killed.
    start = 1;
    tick();
    start = 0;
    $assertcontrol(1, 1, 1);
    $assertkill(0, a.child.pending);
    tick();
    if (a.child.failures != 2 || b.child.failures != 3) $stop;
    $assertcontrol(2, 1, 1);
    // Old entries in the delay ring must remain dead when the first new attempt completes.
    long_start = 1;
    repeat (3) tick();
    #1;
    $assertkill(0, a);
    $asserton(0, a);
    clk = 1;
    #1 clk = 0;
    long_start = 0;
    repeat (11) tick();
    if (a.child.long_failures != 0 || b.child.long_failures != 3) $stop;
    tick();
    if (a.child.long_failures != 1 || b.child.long_failures != 4) $stop;
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
