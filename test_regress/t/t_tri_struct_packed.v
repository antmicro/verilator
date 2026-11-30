// DESCRIPTION: Verilator: Verilog Test module
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2024 Antmicro Ltd
// SPDX-License-Identifier: CC0-1.0

typedef struct packed {logic x;} p_struct_t;

module p_mh (
    inout p_struct_t p_i,
    inout p_struct_t p_o
);
  assign p_o.x = p_i.x;
endmodule

module t;
  wire p_struct_t p_i, p_o;
  p_struct_t drive;
  assign p_i = drive;

  p_mh p_mh (
      p_i,
      p_o
  );

  // Issue #4925: both transitions must cross the packed inout ports.
  task automatic check(input bit expected);
    drive.x = expected;
    #1;
    if (p_o.x !== expected) $fatal(1, "p_o.x=%b expected=%b", p_o.x, expected);
  endtask

  initial begin
    check(0);
    check(1);
    check(0);
    $write("*-* All Finished *-*\n");
    $finish;
  end
endmodule
