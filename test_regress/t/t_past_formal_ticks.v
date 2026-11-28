// DESCRIPTION: Verilator: Verilog Test module
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 Antmicro
// SPDX-License-Identifier: CC0-1.0

module t;
  bit clk;
  int count;
  always #1 clk = !clk;

  sequence previous(int depth);
    $past(count, depth) == count - depth;
  endsequence

  property history(int depth);
    @(posedge clk) count >= 4 |-> previous(depth + 1);
  endproperty

  assert property (history(0)) else $stop;
  assert property (history(2)) else $stop;

  initial begin
    repeat (8) begin
      @(negedge clk);
      ++count;
    end
    $write("*-* All Finished *-*\n");
    $finish;
  end
endmodule
