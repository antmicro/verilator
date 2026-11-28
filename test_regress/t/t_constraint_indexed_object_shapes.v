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

class MixedPackets;
  rand Packet packets[string][-2:0];
endclass

module t;
  initial begin
    automatic NamedPackets named_packets = new;
    automatic QueuedPackets queued_packets = new;
    automatic Packet a = new, b = new;
    int ok;
    begin
      automatic MixedPackets mixed = new;
      automatic Packet header = new, payload = new;
      header.bias = 2;
      payload.bias = 11;
      mixed.packets["header"][-2] = header;
      mixed.packets["header"][0] = payload;
      mixed.packets["alias"][-1] = header;
      header.rows = 2;
      payload.rows = 3;
      ok = mixed.randomize();
      if (ok != 1 || !header.valid(2) || !payload.valid(3)) $stop;

      header.rows = 3;
      payload.rows = 1;
      ok = mixed.randomize() with {packets["alias"][-1].data[0][0][0] == 2;};
      if (ok != 1 || !header.valid(3) || !payload.valid(1)) $stop;

      // A conflicting constraint through the alias must preserve both packets.
      ok = mixed.randomize() with {packets["alias"][-1].data[0][0][0] == 64;};
      if (ok != 0 || !header.valid(3) || !payload.valid(1)) $stop;
    end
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
