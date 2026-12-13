// DESCRIPTION: Verilator: Bind inherited unpacked fields before each derived solve
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

typedef enum bit [1:0] {Standard, Dual, Quad} mode_t;
typedef enum bit [1:0] {None, RxOnly, TxOnly, Bidir} dir_t;
typedef struct {
  rand mode_t mode;
  rand dir_t direction;
  rand bit active;
} cmd_t;

class Base;
  rand cmd_t cmd;
  rand int count;
  constraint count_c {count inside {[1:10]};}
endclass

class Middle extends Base;
endclass

class Child extends Middle;
  constraint control_c {
    cmd.direction == Bidir;
    cmd.mode == Standard;
  }
endclass

module t;
  initial begin
    Child child;
    Base base;
    child = new;
    base = child;
    repeat (4) begin
      if (base.randomize() != 1) $stop;
      if (base.cmd.direction != Bidir || base.cmd.mode != Standard) $stop;
      if (!(base.count inside {[1:10]})) $stop;
    end
    $write("*-* All Finished *-*\n");
    $finish;
  end
endmodule
