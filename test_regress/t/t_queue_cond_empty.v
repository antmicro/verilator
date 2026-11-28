// DESCRIPTION: Verilator: Verilog Test module
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 Antmicro
// SPDX-License-Identifier: CC0-1.0

module t;
  typedef int queue_t[$];
  typedef int array_t[];
  queue_t src = '{3, 5, 8};
  queue_t q;
  array_t a;
  bit choose;

  function automatic queue_t select_queue(bit sel);
    return sel ? {} : src[1:$];
  endfunction

  initial begin
    repeat (2) begin
      q = select_queue(choose);
      if (choose ? q.size() != 0 : (q.size() != 2 || q[0] != 5 || q[1] != 8)) $stop;
      q = choose ? src : {};
      if (choose ? q != src : q.size() != 0) $stop;
      q = choose ? {} : {};
      if (q.size() != 0) $stop;
      a = '{7};
      a = choose ? {} : a;
      if (a.size() != (choose ? 0 : 1)) $stop;
      a = '{9};
      a = choose ? a : {};
      if (choose ? (a.size() != 1 || a[0] != 9) : a.size() != 0) $stop;
      q = choose ? queue_t'({}) : (choose ? {} : src);
      if (q.size() != (choose ? 0 : src.size())) $stop;
      a = array_t'({});
      if (a.size() != 0) $stop;
      choose = !choose;
    end
    $write("*-* All Finished *-*\n");
    $finish;
  end
endmodule
