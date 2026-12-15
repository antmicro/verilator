// DESCRIPTION: Verilator: Solve array sizes before reductions over their elements
// SPDX-FileCopyrightText: 2026 Antmicro
// SPDX-License-Identifier: CC0-1.0

class Payload;
  rand int entries[$];
  rand bit [7:0] bytes[];
  rand int total;
  int length;
  constraint shape {
    bytes.size() == length;
    entries.size() == length;
  }
  constraint sums {
    entries.sum() == total;
    bytes.sum() with (int'(item)) == total;
  }
endclass

class Request;
  rand Payload p = new;
  constraint goal { p.total == 10; }
endclass

class IndexCount;
  rand int counts[];
  rand int values[];
  constraint shape {
    values.size() inside {[1:3]};
    values.size() == counts.sum();
  }
endclass

module t;
  initial begin
    automatic Request r = new;
    automatic IndexCount c = new;
    for (int i = 1; i <= 4; ++i) begin
      r.p.length = i;
      if (r.randomize() != 1) $stop;
      if (r.p.entries.size() != i || r.p.entries.sum() != 10) $stop;
      if (r.p.bytes.size() != i || (r.p.bytes.sum() with (int'(item))) != 10) $stop;
    end
    r.p.entries.delete();
    r.p.bytes = new[0];
    if (r.randomize() with { p.entries.sum() == 10; } != 1) $stop;
    if (r.p.entries.size() != 4 || r.p.entries.sum() != 10) $stop;
    if (r.randomize() with { p.entries.sum() == 9; } != 0) $stop;

    c.counts = new[1];
    c.counts.rand_mode(0);
    for (int i = 1; i <= 3; ++i) begin
      c.counts[0] = i;
      if (c.randomize() != 1 || c.values.size() != i) $stop;
    end
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
