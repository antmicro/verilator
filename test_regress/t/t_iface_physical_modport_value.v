// DESCRIPTION: Verilator: Pass an indexed physical modport to a virtual-interface
// constructor and verify that writes reach only the selected instance.
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

// verilog_format: off
`define stop $stop
`define checkh(gotv,expv) do if ((gotv) !== (expv)) begin $write("%%Error: %s:%0d:  got=%0x exp=%0x (%s !== %s)\n", `__FILE__,`__LINE__, (gotv), (expv), `"gotv`", `"expv`"); `stop; end while(0);
// verilog_format: on

interface Link #(
    parameter int WIDTH = 4
);
  bit [WIDTH-1:0] value;
  modport Writer(output value);
  modport Reader(input value);
endinterface

class Channel #(
    type T = bit
);
  static int constructed;
  T view;
  function new(T port);
    constructed++;
    view = port;
  endfunction
endclass

module leaf;
  Link #(8) ports[3:2] ();
endmodule

module t;
  leaf a (), b ();
  Channel #(virtual Link #(8).Writer) first;
  Channel #(virtual Link #(8).Writer) second;
  Link #(4) small_port();
  typedef Channel #(virtual Link #(8).Writer) WideWriter;
  typedef Channel #(virtual Link #(8).Reader) WideReader;
  typedef Channel #(virtual Link #(4).Reader) NarrowReader;
  initial begin
    automatic WideReader same_width = new(t.a.ports[3].Reader);
    automatic NarrowReader other_width = new(small_port);
    first = new(t.a.ports[3].Writer);
    second = new(t.b.ports[2].Writer);
    first.view.value = 8'h3a;
    second.view.value = 8'h2b;
    `checkh(a.ports[3].value, 8'h3a);
    `checkh(a.ports[2].value, 8'h00);
    `checkh(b.ports[2].value, 8'h2b);
    `checkh(b.ports[3].value, 8'h00);
    small_port.value = 4'hb;
    `checkh(same_width.view.value, 8'h3a);
    `checkh(other_width.view.value, 4'hb);
    `checkh(WideWriter::constructed, 2);
    `checkh(WideReader::constructed, 1);
    `checkh(NarrowReader::constructed, 1);
    $write("*-* All Finished *-*\n");
    $finish;
  end
endmodule
