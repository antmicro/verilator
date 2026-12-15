// DESCRIPTION: Resolve nested object arrays through the current parent handle
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0
class Header;
  rand bit [7:0] length;
endclass
class IPv6;
  rand Header extensions[];
  function new;
    extensions = new[2];
    foreach (extensions[i]) extensions[i] = new;
  endfunction
endclass
class Packet;
  rand IPv6 ipv6;
  rand bit flag;
  int bias;
  constraint c {
    foreach (ipv6.extensions[i]) ipv6.extensions[i].length == 8'(i + bias);
  }
  function new;
    ipv6 = new;
  endfunction
endclass
module t;
  initial begin
    automatic Packet p = new;
    IPv6 saved;
    for (int bias = 1; bias < 4; ++bias) begin
      saved = p.ipv6;
      saved.extensions[0].length = 42;
      p.ipv6 = new;
      p.bias = bias;
      if ((p.randomize() with { flag == 1; }) == 0) $fatal(1, "randomize failed");
      if (p.ipv6.extensions.size() != 2) $fatal(1, "wrong array size");
      foreach (p.ipv6.extensions[i])
        if (p.ipv6.extensions[i].length != 8'(i + bias)) $fatal(1, "wrong length");
      if (saved.extensions[0].length != 42) $fatal(1, "stale registration");
    end
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
