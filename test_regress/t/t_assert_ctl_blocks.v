// DESCRIPTION: Verilator: SystemVerilog regression test
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

// verilog_format: off
`define stop $stop
`define checkd(gotv,expv) do if ((gotv) !== (expv)) begin $write("%%Error: %s:%0d: got=%0d exp=%0d\n", `__FILE__, `__LINE__, (gotv), (expv)); `stop; end while (0);
// verilog_format: on

module counter #(parameter int Step = 1) (input bit clk);
  int hits;
  watched: assert property (@(posedge clk) 1) hits += Step;
endmodule

module control;
  task automatic stop_peer;
    $assertoff(0, host.peer.watched);
  endtask
endmodule

module host #(parameter int Step = 1) (input bit clk);
  counter #(Step) peer(clk);
  control ctl();
  if (1) begin : selected
    int hits;
    assert property (@(posedge clk) 1) ++hits;
    watched: assert property (@(posedge clk) 1) ++hits;
    counter sub(clk);
  end
  int outer_count, inner_count;
  always @(posedge clk) begin : proc_block
    outer: assert (1) begin
      ++outer_count;
      inner: assert (1) ++inner_count;
    end
  end
endmodule

module t;
  bit clk;
  host #(1) left(clk);
  host #(2) right(clk);

  task automatic tick;
    #1 clk = 1;
    #1 clk = 0;
  endtask

  initial begin
    left.ctl.stop_peer();
    $assertoff(1, left.selected);
    $assertoff(0, left.proc_block.outer.inner);
    $asserton(0, left.proc_block.outer);
    tick();
    `checkd(left.peer.hits, 0)
    `checkd(right.peer.hits, 2)
    `checkd(left.selected.hits, 0)
    `checkd(left.selected.sub.hits, 1)
    `checkd(right.selected.hits, 2)
    `checkd(left.outer_count, 1)
    `checkd(left.inner_count, 0)

    $assertoff(0, left.selected);
    $asserton(0, left.proc_block);
    tick();
    `checkd(left.selected.sub.hits, 1)
    `checkd(right.selected.sub.hits, 2)
    `checkd(left.outer_count, 2)
    `checkd(left.inner_count, 1)
    `checkd(right.inner_count, 2)
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
