// DESCRIPTION: Verilator: Callbacks for a constrained object shared by associative array elements
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

// verilog_format: off
`define stop $stop
`define checkd(gotv,expv) do if ((gotv) !== (expv)) begin $write("%%Error: %s:%0d:  got=%0d exp=%0d\n", `__FILE__,`__LINE__, (gotv), (expv)); `stop; end while(0);
// verilog_format: on

class Constrained;
  rand byte unsigned value;
  byte unsigned expected;
  int pres, posts;
  constraint c { value == expected; }
  function void pre_randomize(); ++pres; endfunction
  function void post_randomize(); ++posts; endfunction
endclass

class Aliases;
  rand Constrained slots[string];
endclass

module t;
  initial begin
    automatic Aliases aliases = new;
    automatic Constrained item = new;
    int success;
    aliases.slots["left"] = item;
    aliases.slots["right"] = item;
    item.expected = 71;
    success = aliases.randomize();
    `checkd(success, 1);
    `checkd(item.value, 8'd71);
    `checkd(item.pres, 1);
    `checkd(item.posts, 1);
    item.expected = 39;
    success = item.randomize();
    `checkd(success, 1);
    `checkd(item.value, 8'd39);
    `checkd(item.pres, 2);
    `checkd(item.posts, 2);
    $write("*-* All Finished *-*\n");
    $finish;
  end
endmodule
