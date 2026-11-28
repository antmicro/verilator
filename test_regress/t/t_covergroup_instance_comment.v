// DESCRIPTION: Verilator: Verilog Test module
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 Antmicro
// SPDX-License-Identifier: CC0-1.0

module t;
  covergroup cg(input string label_text) with function sample(bit a, bit b);
    option.comment = {"group ", label_text};
    p: coverpoint a { option.comment = label_text; }
    q: coverpoint b;
    pq: cross p, q { option.comment = {"cross ", label_text}; }
  endgroup

  cg active, retired;
  initial begin
    active = new("first instance");
    retired = new("second instance");
    if (active.option.comment != "group first instance" || active.p.option.comment != "first instance"
        || active.pq.option.comment != "cross first instance" || active.q.option.comment != "") $stop;
    if (retired.p.option.comment != "second instance") $stop;
    active.sample(0, 0);
    retired.sample(1, 1);
    active.p.option.comment = "changed after sampling";
    retired.pq.option.comment = "a changed cross on a retired instance";
    retired.option.comment = "a changed group on a retired instance";
    retired = null;
    #1;
    $write("*-* All Finished *-*\n");
    $finish;
  end
endmodule
