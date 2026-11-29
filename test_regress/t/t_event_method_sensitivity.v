// DESCRIPTION: Verilator: Verilog Test module
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

module t;
  class Sample;
    int value;
    function int read_value();
      return value;
    endfunction
  endclass
  Sample sample = new;
  int changes, rises, falls, observed;
  bit waiter_done;

  always @(sample.read_value()) begin
    if ($time > 0) begin
      ++changes;
      observed = sample.read_value();
    end
  end
  always @(posedge bit'(sample.read_value())) if ($time > 0) ++rises;
  always @(negedge bit'(sample.read_value())) if ($time > 0) ++falls;

  initial begin
    #1;
    @(sample.read_value());
    if ($time != 2) $stop;
    waiter_done = 1;
  end

  initial begin
    #2;
    sample.value = 7;
    #2;
    if (!waiter_done || changes != 1 || rises != 1 || falls != 0 || observed != 7) $stop;
    sample.value = 7;
    #2;
    if (changes != 1 || rises != 1 || falls != 0) $stop;
    sample.value = 4;
    #2;
    if (changes != 2 || rises != 1 || falls != 1 || observed != 4) $stop;
    $write("*-* All Finished *-*\n");
    $finish;
  end
endmodule
