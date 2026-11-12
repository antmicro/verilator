// DESCRIPTION: Verilator: Verilog Test module
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

class preferred;
  rand bit [3:0] x;
  constraint defaults { soft x == 5; }
  constraint choices { soft x dist {5, 8}; }
endclass
class release_default;
  rand bit [3:0] x;
  constraint defaults { soft x == 5; }
  constraint choices {
    disable soft x;
    soft x dist {5, 8};
  }
endclass
class pinned;
  rand bit [3:0] x;
  constraint choices { soft x dist {5, 8}; }
  constraint fixed_value { x == 12; }
endclass
class weighted;
  rand bit x;
  constraint select_x {
    soft x == 0;
    x dist {0 := 1, 1 := 8};
  }
endclass
module t;
  initial begin
    automatic preferred p = new;
    automatic release_default r = new;
    automatic pinned f = new;
    automatic weighted w = new;
    int kept, released, fixed_value, weighted0, ok;
    repeat (128) begin
      ok = p.randomize();
      if (ok != 1 || !(p.x inside {5, 8})) $fatal;
      kept += int'(p.x == 5);
      ok = r.randomize();
      if (ok != 1 || !(r.x inside {5, 8})) $fatal;
      released += int'(r.x == 8);
      ok = f.randomize();
      fixed_value += int'(ok == 1 && f.x == 12);
      ok = w.randomize();
      weighted0 += int'(ok == 1 && w.x == 0);
    end
    $display("kept=%0d released8=%0d hard_pin=%0d hard_draw_soft0=%0d",
             kept, released, fixed_value, weighted0);
    if (kept != 128 || released < 33 || released > 95 || fixed_value != 128 || weighted0 != 128) $fatal;
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
