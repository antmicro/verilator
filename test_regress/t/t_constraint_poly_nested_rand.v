// DESCRIPTION: Verilator: Nested rand fields declared below a handle's static type
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

// verilog_format: off
`define stop $stop
`define checkd(gotv, expv) \
  do begin \
    automatic int got = int'(gotv); \
    if (got !== (expv)) begin $write("%%Error: %s:%0d: got=%0d exp=%0d\n", `__FILE__, `__LINE__, got, (expv)); `stop; end \
  end while (0)
// verilog_format: on

class leaf;
  rand bit bits[2];
  constraint value { bits[0] == 1; }
endclass

class zero_leaf extends leaf;
  constraint value { bits[0] == 0; }
endclass

class item;
endclass

class script extends item;
  rand leaf row;
  bit conflict;
  constraint parent_rule { if (conflict) row.bits[0] == 0; }
  function new;
    row = new;
  endfunction
endclass

class other_script extends item;
  rand zero_leaf row;
  function new;
    row = new;
  endfunction
endclass

class owner;
  rand item member;
endclass

class indexed_owner;
  rand item members[3];
endclass

module t;
  initial begin
    int randomize_result;
    automatic owner o = new;
    automatic indexed_owner indexed = new;
    automatic script s = new;
    automatic other_script other = new;
    automatic item plain = new;

    o.member = s;
    s.conflict = 1;
    randomize_result = o.randomize();
    `checkd(randomize_result, 0);
    s.row.value.constraint_mode(0);
    randomize_result = o.randomize();
    `checkd(randomize_result, 1);
    `checkd(s.row.bits[0], 0);
    s.row.value.constraint_mode(1);
    s.conflict = 0;
    randomize_result = o.randomize();
    `checkd(randomize_result, 1);
    `checkd(s.row.bits[0], 1);

    o.member = other;
    other.row.bits[0] = 1;
    randomize_result = o.randomize();
    `checkd(randomize_result, 1);
    `checkd(other.row.bits[0], 0);
    o.member = plain;
    randomize_result = o.randomize();
    `checkd(randomize_result, 1);
    o.member = null;
    randomize_result = o.randomize();
    `checkd(randomize_result, 1);

    indexed.members[0] = s;
    indexed.members[1] = other;
    indexed.members[2] = plain;
    s.conflict = 1;
    randomize_result = indexed.randomize();
    `checkd(randomize_result, 0);
    s.conflict = 0;
    s.row.bits[0] = 0;
    other.row.bits[0] = 1;
    randomize_result = indexed.randomize();
    `checkd(randomize_result, 1);
    `checkd(s.row.bits[0], 1);
    `checkd(other.row.bits[0], 0);

    indexed.members[0] = other;
    indexed.members[1] = null;
    indexed.members[2] = s;
    s.row.bits[0] = 0;
    other.row.bits[0] = 1;
    randomize_result = indexed.randomize();
    `checkd(randomize_result, 1);
    `checkd(s.row.bits[0], 1);
    `checkd(other.row.bits[0], 0);

    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
