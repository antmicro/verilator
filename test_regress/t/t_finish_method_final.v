// DESCRIPTION: Verilator: A new $finish inside final stops the remaining final procedures
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 Antmicro
// SPDX-License-Identifier: CC0-1.0

class Termination;
  function void request(bit stop_now);
    if (stop_now) begin
      $finish;
      $stop;
    end
  endfunction
endclass

module t;
  Termination obj;
  int entries;

  initial begin
    obj = new;
    fork
      begin
        #1;
        $finish;
        $stop;
      end
    join
    $stop;
  end

  function automatic void run_final();
    // Either final procedure may run first.
    if (++entries != 1) $stop;
    obj.request(0);
    $write("*-* All Finished *-*\n");
    obj.request(1);
    $stop;
  endfunction

  final run_final();
  final run_final();
endmodule
