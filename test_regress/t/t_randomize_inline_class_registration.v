// DESCRIPTION: Verilator: Solver fields registered during nested inline randomization
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

class Packet;
  rand bit [2:0] length;
  rand bit kind;
  constraint parity { kind == length[0]; }
endclass

class Worker;
  rand bit [2:0] length;
  rand bit kind;
  constraint parity { kind == length[0]; }

  function void make_packet();
    Packet pkt = new;
    if (pkt.randomize() with {length == local::length;} != 1) $fatal(1, "Packet solve failed");
    if (pkt.length != length || pkt.kind != length[0]) $fatal(1, "Incorrect packet fields");
  endfunction
endclass

module t;
  initial begin
    Worker worker;
    worker = new;
    for (int i = 0; i < 8; ++i) begin
      if (worker.randomize() with {length == 3'(i);} != 1) $fatal(1, "Worker solve failed");
      if (worker.length != 3'(i) || worker.kind != i[0]) $fatal(1, "Incorrect worker fields");
      worker.make_packet();
    end
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
