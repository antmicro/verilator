// DESCRIPTION: Verilator: Verilog Test module
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

class base_item;
endclass
class owner;
  rand base_item member;
endclass
module t;
  bit requested;
  class item extends base_item;
    rand bit value;
`ifdef QUALIFIED
    constraint match_request { value == $root.t.requested; }
`else
    constraint match_request { value == requested; }
`endif
  endclass
  initial begin
    owner parent;
    item child;
    parent = new;
    child = new;
    parent.member = child;
    for (int i = 0; i < 2; ++i) begin
      requested = i[0];
      if (parent.randomize() != 1 || child.value != requested) $fatal;
    end
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
