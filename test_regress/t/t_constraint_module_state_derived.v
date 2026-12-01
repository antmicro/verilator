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

module source_lane #(parameter bit [3:0] OFFSET = 0);
  bit [3:0] requested;
  if (1) begin : cfg
    bit [3:0] mask;
  end

  function automatic bit [3:0] shifted(input bit [3:0] offset);
    return requested + offset;
  endfunction

  class local_item extends base_item;
    rand bit [3:0] value;
    rand bit [3:0] delta;
    rand bit [3:0] shifted_constant;
    constraint match_lane {
      delta == OFFSET;
      shifted_constant == shifted(OFFSET);
      value == (shifted(delta) ^ cfg.mask);
    }
  endclass

  local_item child;
  function automatic base_item make_item();
    child = new;
    return child;
  endfunction
endmodule

module t;
  source_lane #(1) a(), b();
  source_lane #(5) c();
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
    begin
      base_item children[3];
      children[0] = a.make_item();
      children[1] = b.make_item();
      children[2] = c.make_item();
      for (int i = 0; i < 16; ++i) begin
        a.requested = 4'(i);
        b.requested = ~a.requested;
        c.requested = a.requested ^ 4'ha;
        a.cfg.mask = 4'h1;
        b.cfg.mask = 4'h3;
        c.cfg.mask = 4'hc;
        foreach (children[j]) begin
          parent.member = children[j];
          if (parent.randomize() != 1) $stop;
        end
        if (a.child.shifted_constant != 4'(a.requested + 1)
            || b.child.shifted_constant != 4'(b.requested + 1)
            || c.child.shifted_constant != 4'(c.requested + 5)) $stop;
        if (a.child.value != (4'(a.requested + 1) ^ a.cfg.mask)) $stop;
        if (b.child.value != (4'(b.requested + 1) ^ b.cfg.mask)) $stop;
        if (c.child.value != (4'(c.requested + 5) ^ c.cfg.mask)) $stop;
      end
    end
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
