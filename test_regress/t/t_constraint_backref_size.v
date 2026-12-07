// DESCRIPTION: Verilator: Resize a parent queue using the enabled constraint on one child
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

// verilog_format: off
`define stop $stop
`define checkd(gotv,expv) do if ((gotv) !== (expv)) begin $write("%%Error: %s:%0d:  got=%0d exp=%0d\n", `__FILE__,`__LINE__, (gotv), (expv)); `stop; end while(0);
// verilog_format: on

module t;
  typedef class Holder;
  class Rule;
    Holder parent;
    int wanted;
    bit enabled = 1;
    constraint shape {if (enabled) parent.entries.size() == wanted;}
  endclass

  class Holder;
    rand Rule rules[$];
    rand int entries[$:15];
    constraint contents {foreach (entries[i]) entries[i] == i + 5;}
  endclass

  class Direct;
    rand bit enabled;
    rand int entries[$:15];
    constraint shape { if (enabled) entries.size() == 3; }
  endclass

  initial begin
    Holder h;
    Direct direct;
    int scoped[$:15];
    bit enabled;
    Rule a, b;
    int success;
    h = new;
    a = new;
    a.parent = h;
    a.wanted = 2;
    b = new;
    b.parent = h;
    b.wanted = 4;
    h.rules = {a, b};

    // The child whose constraint is enabled selects the size of the same parent queue.
    a.shape.constraint_mode(0);
    success = h.randomize();
    `checkd(success, 1);
    `checkd(h.entries.size(), 4);
    foreach (h.entries[i]) `checkd(h.entries[i], i + 5);
    a.shape.constraint_mode(1);
    b.shape.constraint_mode(0);
    success = h.randomize();
    `checkd(success, 1);
    `checkd(h.entries.size(), 2);
    foreach (h.entries[i]) `checkd(h.entries[i], i + 5);
    begin
      automatic Holder outside = new;
      outside.entries = '{7, 8, 9};
      a.parent = outside;
      a.wanted = 3;
      success = h.randomize();
      `checkd(success, 1);
      `checkd(outside.entries.size(), 3);
      `checkd(outside.entries[0], 7);
      `checkd(h.entries.size(), 2);
      a.wanted = 5;
      success = h.randomize();
      `checkd(success, 0);
      `checkd(outside.entries.size(), 3);
      a.shape.constraint_mode(0);
      success = h.randomize();
      `checkd(success, 1);
      `checkd(h.entries.size(), 2);
    end
    a.parent = h;
    a.shape.constraint_mode(1);
    a.enabled = 0;
    h.entries = '{0, 0, 0, 0, 0};
    success = h.randomize();
    `checkd(success, 1);
    `checkd(h.entries.size(), 5);
    direct = new;
    for (int step = 0; step < 2; ++step) begin
      enabled = step != 0;
      scoped = '{0, 0};
      direct.entries = '{0, 0};
      success = direct.randomize() with { enabled == local::enabled; };
      `checkd(success, 1);
      success = std::randomize(scoped) with { if (enabled) scoped.size() == 3; };
      `checkd(success, 1);
      `checkd(direct.entries.size(), enabled ? 3 : 2);
      `checkd(scoped.size(), direct.entries.size());
    end
    $write("*-* All Finished *-*\n");
    $finish;
  end
endmodule
