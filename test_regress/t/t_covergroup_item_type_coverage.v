// DESCRIPTION: Verilator: Verilog Test module
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 Antmicro
// SPDX-License-Identifier: CC0-1.0

module t;
  covergroup weighted with function sample(bit x, bit y);
    cp: coverpoint x;
    other: coverpoint y;
    cx: cross cp, other;
  endgroup
  covergroup merged with function sample(bit x, bit y);
    type_option.merge_instances = 1;
    cp: coverpoint x;
    other: coverpoint y;
    cx: cross cp, other;
  endgroup
  weighted a, b;
  merged c, d;

  task automatic check_coverage;
    if (b.cp.get_coverage() != 62.5) $stop;
    if (b.cx.get_coverage() != 43.75) $stop;
    if (d.cp.get_coverage() != 100.0) $stop;
    if (d.cx.get_coverage() != 75.0) $stop;
  endtask

  initial begin
    a = new;
    b = new;
    c = new;
    d = new;
    b.cp.option.weight = 3;
    a.cx.option.weight = 3;
    a.sample(0, 0);
    a.sample(1, 0);
    b.sample(0, 1);
    c.sample(0, 0);
    c.sample(1, 0);
    d.sample(0, 1);
    check_coverage();

    // Group weights do not enter either item's weighted average (19.11.3).
    a.option.weight = 0;
    b.option.weight = 0;
    check_coverage();
    b.cp.option.weight = 0;
    a.cx.option.weight = 0;
    if (a.cp.get_coverage() != 100.0 || b.cx.get_coverage() != 25.0) $stop;
    b.cp.option.weight = 3;
    a.cx.option.weight = 3;
    a = null;
    c = null;
    check_coverage();
    b = null;
    d = null;
    check_coverage();
    $write("*-* All Finished *-*\n");
    $finish;
  end
endmodule
