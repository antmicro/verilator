// DESCRIPTION: Verilator: Optional subarray sizes preserve inactive dimensions
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

module t;
  class Matrix;
    rand bit take;
    rand bit values[][][$:5];
    int count, size_hint;
    bit [1:0] force_take;
    constraint outer_shape {
      values.size() == count;
      foreach (values[i]) values[i].size() == 2;
      if (force_take < 2) take == force_take[0];
    }
    constraint shape {
      foreach (values[i,j]) {
        if (take && j == 0) values[i][j].size() == 2;
        if (!take && j == 1) soft values[i][j].size() == size_hint;
      }
    }
  endclass
  class SoftOnly;
    rand bit rows[2][$:5];
    bit drop;
    constraint defaults {
      foreach (rows[i]) soft rows[i].size() == i+1;
      soft rows[0].size() == 3;
      if (drop) disable soft rows;
    }
  endclass
  class InlineOnly;
    rand bit select_row;
    rand bit rows[2][$:5];
  endclass
  class CoupledRows;
    rand bit rows[][$:4];
    int index, mode;
    constraint extents {
      rows.size() inside {[2:4]};
      rows[1].size() == rows.size() + 1;
      foreach (rows[i]) if (i != 1) rows[i].size() == rows.size() + i;
      soft rows.size() == 2;
      soft rows[index].size() == 4;
      if (mode == 1) disable soft rows[index];
      if (mode == 2) soft rows.size() == 2;
      if (mode == 3) rows.size() == 2;
    }
  endclass
  class IndexedRows;
    rand bit rows[][$:4];
    rand int pick, skip_row;
    int selected, disabled;
    constraint defaults {
      rows.size() == 2;
      pick == selected;
      skip_row == disabled;
      soft rows[pick].size() == 4;
    }
  endclass
  initial begin
    automatic Matrix m = new;
    automatic int hits[2];
    automatic SoftOnly defaults = new;
    automatic InlineOnly q = new;
    automatic CoupledRows coupled = new;
    automatic IndexedRows indexed = new;
    indexed.rows = new[2];
    for (int step = 0; step < 8; step++) begin
      int expected;
      indexed.selected = int'(step[0]);
      indexed.disabled = int'(step[1]);
      foreach (indexed.rows[i]) indexed.rows[i] = '{1};
      if (step[2]) begin
        if (indexed.randomize() with {disable soft rows[skip_row].size();} != 1)
          $fatal(1, "failed to randomize with a disabled row size");
      end else if (indexed.randomize() with {disable soft rows[skip_row];} != 1)
        $fatal(1, "failed to solve indexed sizes");
      expected = indexed.selected == indexed.disabled ? 1 : 4;
      if (indexed.pick != indexed.selected || indexed.skip_row != indexed.disabled
          || indexed.rows[indexed.selected].size() != expected
          || indexed.rows[1 - indexed.selected].size() != 1)
        $fatal(1, "incorrect indexed size or disable at step %0d", step);
    end
    coupled.index = 1;
    for (int n = 0; n < 4; ++n) begin
      coupled.mode = n;
      if (coupled.randomize() != 1 || coupled.rows.size() != (n == 0 ? 3 : 2))
        $fatal(1, "indexed size preference, mode %0d", n);
      foreach (coupled.rows[i]) if (coupled.rows[i].size() != coupled.rows.size() + i)
        $fatal(1, "coupled row %0d", i);
    end
    coupled.mode = 0;
    if (coupled.randomize() with {soft rows.size() == 2;} != 1 || coupled.rows.size() != 2)
      $fatal(1, "inline size preference");
    coupled.rows.rand_mode(0);
    if (coupled.randomize() != 1 || coupled.rows.size() != 2 || coupled.rows[1].size() != 3)
      $fatal(1, "frozen row sizes");
    if (defaults.randomize() != 1 || defaults.rows[0].size() != 3 || defaults.rows[1].size() != 2)
      $fatal(1, "later soft did not override the earlier size");
    defaults.rows[0].delete();
    defaults.rows[1].push_back(0);
    defaults.drop = 1;
    if (defaults.randomize() != 1 || defaults.rows[0].size() != 0 || defaults.rows[1].size() != 3)
      $fatal(1, "disabled sizing soft changed a queue");
    for (int n=0; n<16; n++) begin
      q.rows[0].delete();
      q.rows[1].delete();
      if (q.randomize() with {
        if (select_row) rows[0].size() == 3;
        else rows[1].size() == 4;
      } != 1 || q.rows[0].size() != (q.select_row ? 3 : 0)
          || q.rows[1].size() != (q.select_row ? 0 : 4))
        $fatal(1, "inline then/else");
    end
    m.count = 1;
    m.force_take = 1;
    m.size_hint = 3;
    if (m.randomize() != 1 || m.values[0][0].size() != 2 || m.values[0][1].size() != 0)
      $fatal(1, "active hard on new row");
    m.force_take = 0;
    m.count = 2;
    if (m.randomize() != 1 || m.values[0][1].size() != 3 || m.values[1][1].size() != 3
        || m.values[0][0].size() != 2 || m.values[1][0].size() != 0)
      $fatal(1, "active soft and inactive old/new rows");
    if (m.randomize() with {values[0][1].size() == 4;} != 1 || m.values[0][1].size() != 4)
      $fatal(1, "inline hard override");
    m.size_hint = 7;  // A bounded queue cannot accept this soft constraint.
    if (m.randomize() != 1 || m.values[0][1].size() != 4 || m.values[1][1].size() != 3)
      $fatal(1, "dropped soft on existing queues");
    m.values.rand_mode(0);
    m.force_take = 1;
    if (m.randomize() != 0 || m.values[1][0].size() != 0) $fatal(1, "frozen hard");
    m.force_take = 0;
    if (m.randomize() != 1 || m.values[0][1].size() != 4) $fatal(1, "frozen soft");
    m.values.rand_mode(1);
    m.force_take = 2;
    m.size_hint = 3;
    m.take.rand_mode(0);
    for (int n=0; n<2; n++) begin
      m.take = 1'(n);
      m.values[0][0].delete();
      m.values[0][1].delete();
      if (m.randomize() != 1 || m.take != 1'(n)
          || m.values[0][0].size() != (n == 1 ? 2 : 0)
          || m.values[0][1].size() != (n == 1 ? 0 : 3))
        $fatal(1, "frozen random guard %0d", n);
    end
    m.take.rand_mode(1);
    repeat (32) begin
      m.values[0][0].delete();
      m.values[0][1].delete();
      if (m.randomize() != 1) $fatal(1, "free guard solve");
      hits[int'(m.take)]++;
      if (m.values[0][0].size() != (m.take ? 2 : 0)
          || m.values[0][1].size() != (m.take ? 0 : 3))
        $fatal(1, "free guard %0d rows %0d %0d", m.take, m.values[0][0].size(), m.values[0][1].size());
    end
    $display("guard draws %0d %0d", hits[0], hits[1]);
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
