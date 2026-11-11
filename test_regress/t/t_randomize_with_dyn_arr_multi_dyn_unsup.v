// DESCRIPTION: Verilator: Verilog Test module
//
// This file ONLY is placed under the Creative Commons Public Domain
// SPDX-FileCopyrightText: 2026 Antmicro
// SPDX-License-Identifier: CC0-1.0

// verilog_format: off
`define stop $stop
`define checkd(gotv,expv) do if ((gotv) !== (expv)) begin $write("%%Error: %s:%0d:  got=%0d exp=%0d\n", `__FILE__,`__LINE__, (gotv), (expv)); `stop; end while(0);
// verilog_format: on

typedef int int_arr_t[];

class Cls;
  rand int x;
  rand int_arr_t arr[];
  task body();
    int ok;
    int wanted = 0;
    arr = new[2];
    arr[1] = new[2];
    repeat (4) begin
      wanted += 17;
      arr[1][1] = ~wanted;
      // The lexical name denotes a rand field of the very object being solved.
      ok = this.randomize() with {x == local::arr[1][1]; arr[1][1] == local::wanted;};
      `checkd(ok, 1);
      `checkd(x, wanted);
      `checkd(arr[1][1], wanted);
    end
  endtask

  task draw_other(Cls target);
    int ok;
    int before_solve;
    int row = 1;
    target.arr = new[2];
    target.arr[1] = new[2];
    repeat (4) begin
      arr[1][1] += 13;
      before_solve = arr[1][1];
      // The two instances have the same declaration but different storage.
      ok = target.randomize() with {
        x == local::arr[local::row][1];
        arr[1][1] == -1;
      };
      `checkd(ok, 1);
      `checkd(target.x, before_solve);
      `checkd(target.arr[1][1], -1);
      `checkd(arr[1][1], before_solve);
    end
  endtask
endclass

module t;
  Cls c, target;
  initial begin
    c = new;
    c.body();
    target = new;
    c.draw_other(target);
    $write("*-* All Finished *-*\n");
    $finish;
  end
endmodule
