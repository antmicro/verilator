// DESCRIPTION: Verilator: Verilog Test module
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 Antmicro
// SPDX-License-Identifier: CC0-1.0

interface Link #(
    parameter int WIDTH = 4
);
  bit [WIDTH-1:0] value;
  modport Writer(output value);
endinterface

class Channel #(
    type T = bit
);
  T view;
  function new(T port);
    view = port;
  endfunction
endclass

module leaf;
  Link #(8) ports[3:2] ();
  Link #(8) single ();
endmodule

module t;
  localparam int FIRST = 2;
  leaf a ();
  leaf blocks[2] ();
  Link #(8) local_ports[1:0] ();
  Link #(8) local_single ();
  Channel #(virtual Link #(8).Writer) c[6];
  initial begin
    c[0] = new(local_single.Writer);
    c[1] = new(local_ports[1].Writer);
    c[2] = new(a.single.Writer);
    c[3] = new(a.ports[3].Writer);
    c[4] = new(t.blocks[FIRST-2].ports[FIRST+1].Writer);
    c[5] = new(t.blocks[FIRST-1].ports[FIRST].Writer);
    foreach (c[i]) c[i].view.value = 8'(i + 1);
    if (local_single.value != 1 || local_ports[1].value != 2 || local_ports[0].value != 0) $stop;
    if (a.single.value != 3 || a.ports[3].value != 4 || a.ports[2].value != 0) $stop;
    if (blocks[0].ports[2].value != 0 || blocks[0].ports[3].value != 5) $stop;
    if (blocks[1].ports[2].value != 6 || blocks[1].ports[3].value != 0) $stop;
    $write("*-* All Finished *-*\n");
    $finish;
  end
endmodule
