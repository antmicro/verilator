// DESCRIPTION: Verilator: Simultaneous parent and child constraints on a fixed array of handles
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

// verilog_format: off
`define stop $stop
`define checkd(gotv,expv) do if ((gotv) !== (expv)) begin $write("%%Error: %s:%0d:  got=%0d exp=%0d\n", `__FILE__,`__LINE__, (gotv), (expv)); `stop; end while(0);
// verilog_format: on

class leaf;
  rand bit [7:0] value;
  constraint high { value[7:4] == 4'ha; }
endclass

class matrix;
  rand leaf cells[2:3][-1:0];

  function new;
    foreach (cells[i,j]) cells[i][j] = new;
  endfunction

  constraint low {
    foreach (cells[i,j])
      if (cells[i][j] != null)
        cells[i][j].value[3:0] == 4'(2 * (i - 2) + j + 1);
  }
endclass

class Element;
  rand byte unsigned value;
endclass

class Slots;
  rand Element items[2];
  byte unsigned expected;
  constraint values {foreach (items[i]) items[i].value == expected + 8'(i);}
endclass

class Cube;
  rand Element slots[5:4][-2:-1][8:7];
  byte unsigned target[5:4][-2:-1][8:7];
  constraint values {
    foreach (slots[i,j,k])
      if (slots[i][j][k] != null) slots[i][j][k].value == target[i][j][k];
  }
endclass

typedef enum byte unsigned { FIRST = 9, SECOND = 25 } Choice;
class Link;
  rand Link next_link[1];
  rand Choice value;
  Choice target;
  constraint link_value {
    foreach (next_link[i])
      if (next_link[i] != null) next_link[i].value == target;
  }
endclass

module t;
  initial begin
    automatic matrix m = new;
    leaf retired;
    m.cells[3][0] = null;
    m.cells[2][0].high.constraint_mode(0);
    m.cells[2][0].value = 8'h51;
    m.cells[2][0].value.rand_mode(0);
    if (m.randomize() != 1) $stop;
    if (m.cells[2][-1].value != 8'ha0 || m.cells[2][0].value != 8'h51
        || m.cells[3][-1].value != 8'ha2) $stop;

    retired = m.cells[2][-1];
    m.cells[2][-1] = null;
    retired.value = 8'h37;
    m.cells[3][0] = new;
    if (m.randomize() != 1) $stop;
    if (retired.value != 8'h37 || m.cells[2][0].value != 8'h51
        || m.cells[3][-1].value != 8'ha2 || m.cells[3][0].value != 8'ha3) $stop;
    // Fixed array slots can acquire different handles after the owning object is constructed.
    // Randomize the current handles while preserving the value in the released one.
    begin
      automatic Slots slots = new;
      Element previous;
      int ok;
      foreach (slots.items[i]) slots.items[i] = new;
      slots.expected = 8'h20;
      ok = slots.randomize();
      `checkd(ok, 1)
      `checkd(slots.items[0].value, 8'h20)
      `checkd(slots.items[1].value, 8'h21)
      previous = slots.items[0];
      slots.items[0] = new;
      slots.expected = 8'h40;
      ok = slots.randomize();
      `checkd(ok, 1)
      `checkd(slots.items[0].value, 8'h40)
      `checkd(slots.items[1].value, 8'h41)
      `checkd(previous.value, 8'h20)
    end
    begin
      automatic Cube cube = new;
      foreach (cube.slots[i,j,k]) begin
        cube.slots[i][j][k] = new;
        cube.target[i][j][k] = 8'(64*i + 8*j + k);
      end
      cube.slots[5][-1][7] = null;
      if (cube.randomize() != 1) $stop;
      foreach (cube.slots[i,j,k])
        if (cube.slots[i][j][k] != null && cube.slots[i][j][k].value != cube.target[i][j][k]) $stop;

      cube.slots[4][-2][8] = cube.slots[5][-2][7];
      if (cube.randomize() != 0) $stop;
      if (cube.slots[5][-2][7].value != cube.target[5][-2][7]) $stop;
      cube.target[4][-2][8] = cube.target[5][-2][7];
      if (cube.randomize() != 1) $stop;
    end
    begin
      automatic Link root = new;
      automatic Link child = new;
      automatic Link leaf_node = new;
      root.next_link[0] = child;
      root.target = FIRST;
      child.target = SECOND;
      if (root.randomize() != 1 || child.value != 9) $stop;
      child.next_link[0] = leaf_node;
      if (root.randomize() != 1 || child.value != 9 || leaf_node.value != 25) $stop;
      leaf_node.value.rand_mode(0);
      if (root.randomize() != 1 || leaf_node.value != SECOND) $stop;
      child.target = FIRST;
      if (root.randomize() != 0 || leaf_node.value != SECOND) $stop;
      child.next_link[0] = null;
      leaf_node.value = FIRST;
      if (root.randomize() != 1 || child.value != 9 || leaf_node.value != FIRST) $stop;
    end
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
