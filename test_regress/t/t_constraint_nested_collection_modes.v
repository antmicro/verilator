// DESCRIPTION: Verilator: Frozen collections during nested basic randomization
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

module t;
  class Leaf;
    rand bit [7:0] value;
  endclass
  class Group;
    rand Leaf slots[1];
    function new;
      slots[0] = new;
    endfunction
  endclass
  class Parent;
    rand Group groups[2];
    bit [7:0] first, second;
    constraint choose {
      groups[0].slots[0].value == first;
      groups[1].slots[0].value == second;
    }
    function new;
      foreach (groups[i]) groups[i] = new;
    endfunction
  endclass
  Parent p;
  bit [2:0] mask;
  int failures;

  task automatic check_stage(string label, bit want_ok, bit [7:0] want_first,
                             bit [7:0] want_second);
    int ok = p.randomize();
    if (ok != int'(want_ok) || p.groups[0].slots[0].value != want_first
        || p.groups[1].slots[0].value != want_second) begin
      $display("mask=%0d stage=%s ok=%0d first=%0d second=%0d", mask, label, ok,
               p.groups[0].slots[0].value, p.groups[1].slots[0].value);
      failures++;
    end
  endtask

  task automatic exercise();
    bit [7:0] sibling = mask[0] ? 4 : 9;
    p = new;
    p.first = 3;
    p.second = 4;
    check_stage("active", 1, 3, 4);

    if (mask[0]) p.groups.rand_mode(0);
    if (mask[1]) p.groups[0].slots.rand_mode(0);
    if (mask[2]) p.groups[0].slots[0].value.rand_mode(0);
    p.first = 5;
    check_stage("conflict", mask == 0, mask == 0 ? 5 : 3, 4);

    p.first = 3;
    p.second = sibling;
    check_stage("sibling", 1, 3, sibling);

    if (mask[2]) p.groups[0].slots[0].value.rand_mode(1);
    p.first = 6;
    check_stage("leaf_enabled", mask[1:0] == 0, mask[1:0] == 0 ? 6 : 3, sibling);

    if (mask[1]) p.groups[0].slots.rand_mode(1);
    if (mask[0]) p.groups.rand_mode(1);
    p.first = 5;
    p.second = 8;
    check_stage("all_enabled", 1, 5, 8);
  endtask

  initial begin
    for (int i = 0; i < 8; ++i) begin
      mask = i[2:0];
      exercise();
    end
    if (failures != 0) $fatal(1, "failed stages %0d", failures);
    $write("*-* All Finished *-*\n");
    $finish;
  end
endmodule
