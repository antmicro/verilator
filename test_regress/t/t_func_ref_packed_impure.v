// DESCRIPTION: Verilator: impure functions with selected packed ref arguments
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

package p;
  typedef struct packed { logic [123:0] data; bit [31:0] tag; } packet;
  class item; packet pkt; endclass
  packet q[$];
  int calls, idx=0;
  function automatic int index_once(); calls++; return idx; endfunction
  function automatic void mutate(ref packet original, input bit move);
    if (move) begin
      packet guard = '{124'hf, 32'd3};
      idx = 1;
      q.push_front(guard);
    end
    original.data[75] = ~original.data[75];
    original.tag += 7;
  endfunction
  function automatic void propagate(ref packet original, input bit move);
    mutate(original, move);
  endfunction
endpackage
module t;
  import p::*;
  item receiver;

  function automatic void change_receiver(ref packet saved);
    receiver = new;
    receiver.pkt = '0;
    saved.tag += 6;
    if (saved.tag != 8 || receiver.pkt.tag != 0) $stop;
  endfunction

  int external_value;
  int vals[2];
  int out;

  function automatic int observed(const ref int value);
    return value + external_value;
  endfunction

  always_comb out = observed(vals[0]);
  initial begin
    automatic item a = new;
    automatic packet first = '{124'h0, 32'd2};
    q.push_back(first);
    q.push_back(first);
    propagate(q[index_once()],1);
    if (calls != 1 || q[0].tag != 3 || !q[1].data[75] || q[1].tag != 9 || q[2] !== first) $stop;
    a.pkt = first;
    propagate(a.pkt,0);
    if (!a.pkt.data[75] || a.pkt.tag != 9) $stop;
    receiver = new;
    receiver.pkt = first;
    change_receiver(receiver.pkt);
    if (receiver.pkt.tag != 0) $stop;
    #1;
    external_value = 3;
    #1;
    if (out != 3) $stop;
    $write("*-* All Finished *-*\n");
    $finish;
  end
endmodule
