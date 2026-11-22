// DESCRIPTION: Verilator: Verilog Test module
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 Wilson Snyder
// SPDX-License-Identifier: CC0-1.0

class Packet;
  rand byte values[];
  constraint size_c { values.size() dist {2 := 1, 4 := 1}; }
endclass

module t;
  initial begin
    Packet pkt;
    pkt = new;
    pkt.values = new[4];
    pkt.values[0] = 37;
    pkt.values.rand_mode(0);
    repeat (8) begin
      if (pkt.randomize() != 1) $stop;
      if (pkt.values.size() != 4 || pkt.values[0] != 37) $stop;
    end
    pkt.values = new[3];
    if (pkt.randomize() != 0) $stop;
    pkt.values.rand_mode(1);
    repeat (8) begin
      if (pkt.randomize() != 1) $stop;
      if (!(pkt.values.size() inside {2, 4})) $stop;
    end
    $write("*-* All Finished *-*\n");
    $finish;
  end
endmodule
