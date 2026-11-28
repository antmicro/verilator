// DESCRIPTION: Verilator: Verilog Test module
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 Antmicro
// SPDX-License-Identifier: CC0-1.0

module t;
  import "DPI-C" function int digits(input int values[3]);
  import "DPI-C" function void increment(inout int values[3]);
  import "DPI-C" function void fill(output int values[3]);

  int dynamic_values[];
  int queue_values[$];
  initial begin
    dynamic_values = '{1, 2, 3};
    queue_values = '{4, 5, 6};
    if ($test$plusargs("SHORT")) void'(queue_values.pop_back());
    if (digits(dynamic_values) != 123 || digits(queue_values) != 456) $stop;
    increment(dynamic_values);
    if (digits(dynamic_values) != 234) $stop;
    fill(queue_values);
    if (digits(queue_values) != 789) $stop;
    $write("*-* All Finished *-*\n");
    $finish;
  end
`ifdef BAD_ELEMENT
  byte byte_values[$];
  initial void'(digits(byte_values));
`endif
endmodule
