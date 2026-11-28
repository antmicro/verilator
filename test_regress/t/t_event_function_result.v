// DESCRIPTION: Verilator: Verilog Test module
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 Antmicro
// SPDX-License-Identifier: CC0-1.0

class event_pair;
  event first, second;

  function automatic event allocate();
    event fresh;
    return fresh;
  endfunction

  function new;
    first = allocate();
    second = allocate();
  endfunction

  task check;
    bit saw_first, saw_second;
    fork
      begin @first; saw_first = 1; end
      begin @second; saw_second = 1; end
      begin
        #1 ->second;
        #1 if (saw_first || !saw_second) $stop;
        ->first;
        #1 if (!saw_first) $stop;
      end
    join
  endtask
endclass

module t;
  initial begin
    automatic event_pair pair = new;
    pair.check();
    $write("*-* All Finished *-*\n");
    $finish;
  end
endmodule
