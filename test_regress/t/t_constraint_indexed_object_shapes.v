// DESCRIPTION: Verilator: Resize fields reached through indexed class handles
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

class Packet;
  rand byte unsigned data[][][];
  int rows;
  byte unsigned bias;

  constraint contents {
    data.size() == rows;
    foreach (data[i]) data[i].size() == i + 1;
    foreach (data[i, j]) data[i][j].size() == j + 2;
    foreach (data[i, j, k]) data[i][j][k] == 8'(bias + 8'(i) + 8'(j) + 8'(k));
  }

  function bit valid(int expected_rows);
    if (data.size() != expected_rows) return 0;
    foreach (data[i]) if (data[i].size() != i + 1) return 0;
    foreach (data[i, j]) if (data[i][j].size() != j + 2) return 0;
    foreach (data[i, j, k]) if (data[i][j][k] != 8'(bias + 8'(i) + 8'(j) + 8'(k))) return 0;
    return 1;
  endfunction
endclass

class NamedPackets;
  rand Packet packets[string];
endclass

class QueuedPackets;
  rand Packet packets[$];
endclass

module t;
  initial begin
    automatic NamedPackets named_packets = new;
    automatic QueuedPackets queued_packets = new;
    automatic Packet a = new, b = new;
    int ok;
    a.bias = 2;
    b.bias = 11;
    named_packets.packets["header"] = a;
    named_packets.packets["payload"] = b;
    named_packets.packets["alias"] = a;
    named_packets.packets["empty"] = null;
    queued_packets.packets = '{a, null, b, a};
    for (int kind = 0; kind < 2; ++kind) begin
      for (int step = 0; step < 3; ++step) begin
        a.rows = 1 + step;
        b.rows = 3 - step;
        if (kind == 0) ok = named_packets.randomize();
        else ok = queued_packets.randomize();
        if (ok != 1 || !a.valid(a.rows) || !b.valid(b.rows)) $stop;
      end
      // An impossible size for one receiver must preserve both previous shapes and values.
      a.rows = 1;
      b.rows = -1;
      if (kind == 0) ok = named_packets.randomize();
      else ok = queued_packets.randomize();
      if (ok != 0 || !a.valid(3) || !b.valid(1)) $stop;
    end
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
