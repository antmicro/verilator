// DESCRIPTION: Verilator: Select unpacked struct fields at random indices
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

class chooser;
  typedef struct {
    string name;
    bit eligible;
    bit [95:0] mask;
  } desc_t;
  local desc_t rows[$];
  rand bit write_op;
  rand int unsigned chosen;
  constraint valid {
    chosen < rows.size();
    if (!write_op) rows[chosen].eligible;
  }
  function void load(int unsigned target);
    rows.delete();
    for (int unsigned i = 0; i < 4; i++) begin
      rows.push_back('{$sformatf("row%0d", i), i == target, 96'(i) + 1});
    end
  endfunction
  function void check(int unsigned target);
    int unsigned idx;
    bit require_eligible;
    require_eligible = 1;
    load(target);
    if (randomize() with {write_op == 0;} != 1 || chosen != target) $stop;
    if (randomize() with {write_op == 1; chosen == ((target + 1) % 4);} != 1) $stop;
    if (std::randomize(idx) with {
      idx < rows.size();
      require_eligible -> rows[idx].eligible;
    } != 1) $stop;
    if (idx != target || rows[idx].name != $sformatf("row%0d", target)) $stop;
    if (std::randomize(idx) with {idx >= rows.size(); rows[idx].eligible;} != 0) $stop;
    foreach (rows[i]) begin
      if (rows[i].eligible != (i == target) || rows[i].mask != (96'(i) + 1)) $stop;
    end
  endfunction
endclass
module t;
  typedef struct {
    rand bit [3:0] data;
    bit [3:0] tag;
  } entry_t;

  initial begin
    chooser c;
    entry_t records[16];
    entry_t queue[$];
    bit [3:0] idx;
    c = new;
    for (int i = 0; i < 4; i++) c.check(i);
    foreach (records[i]) records[i].tag = 4'(i);
    for (int target = 0; target < 16; target++) begin
      if (std::randomize(records, idx) with {
        records[idx].tag == 4'(target);
        records[idx].data == 5;
      } != 1) $stop;
      if (idx != 4'(target) || records[idx].data != 5) $stop;
      foreach (records[i]) if (records[i].tag != 4'(i)) $stop;
    end
    queue = '{'{0, 2}, '{0, 3}, '{0, 4}};
    if (std::randomize(queue, idx) with {
      queue.size() == 3;
      queue[idx].tag == 4;
      queue[idx].data == 6;
    } != 1) $stop;
    if (idx != 2 || queue[idx].data != 6 || queue[1].tag != 3) $stop;
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
