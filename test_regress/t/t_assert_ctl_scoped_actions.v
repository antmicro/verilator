// DESCRIPTION: Verilator: SystemVerilog test module
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

module leaf(input clk, input bit expect_pending);
  int passes, fails, vacuous, nonvacuous;
  task automatic sample_immediate;
    assert (1) ++passes;
    assert (0) else ++fails;
  endtask
  assert property (@(posedge clk) 0 |-> ##1 1) ++vacuous;
  assert property (@(posedge clk) 1 |-> ##1 1) ++nonvacuous;
  // The fail action on an unfinished strong property executes during finalization.
  pending: assert property (@(posedge clk) s_always[1:3] 1'b1)
  else begin
    if (!expect_pending) $stop;
    $display("*-* All Finished *-*");
  end
endmodule

module t;
  bit clk;
  leaf a(clk, 1'b0), b(clk, 1'b1);
  task automatic tick;
    #1 clk = 1;
    #1 clk = 0;
  endtask

  initial begin
    $assertpassoff(0, a);
    $assertfailoff(0, b);
    a.sample_immediate();
    b.sample_immediate();
    if (a.passes != 0 || a.fails != 1 || b.passes != 1 || b.fails != 0) $stop;
    // A global action update only supersedes matching action kinds and type masks.
    $assertcontrol(6, 1, 1);
    a.sample_immediate();
    if (a.passes != 0) $stop;
    $assertpassoff;
    $assertnonvacuouson(0, a);
    a.sample_immediate();
    b.sample_immediate();
    if (a.passes != 1 || b.passes != 1 || b.fails != 0) $stop;
    tick();
    tick();
    if (a.vacuous != 0 || a.nonvacuous != 1 || b.vacuous != 0 || b.nonvacuous != 0) $stop;
    $assertpasson;
    $assertvacuousoff(0, b);
    tick();
    if (a.vacuous != 1 || a.nonvacuous != 2 || b.vacuous != 0 || b.nonvacuous != 1) $stop;
    // A global lock also freezes scoped actions selected by that type/directive.
    $assertcontrol(1, 2, 1);
    $assertfailon(0, b);
    b.sample_immediate();
    if (b.fails != 0) $stop;
    $assertcontrol(2, 2, 1);
    $assertfailon(0, b);
    b.sample_immediate();
    if (b.fails != 1) $stop;
    $assertfailoff(0, a.pending);
    $finish;
  end
endmodule
