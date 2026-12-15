// DESCRIPTION: Verilator: Verilog Test module
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 Antmicro
// SPDX-License-Identifier: CC0-1.0

interface pins;
  bit oe;

  function automatic void drive(input bit val);
    oe = val;
  endfunction
endinterface

interface bus_if;
  pins p ();

  function automatic void drive(input bit val);
    p.drive(val);
  endfunction
endinterface

module t;
  bus_if a ();
  bus_if b ();
  virtual bus_if outer;
  virtual pins inner;
  wire [1:0] observed = {b.p.oe, a.p.oe};

  initial begin
    outer = a;
    inner = a.p;
    #1;
    outer.drive(1);
    #1;
    if (observed !== 2'b01) $stop;
    inner.drive(0);
    #1;
    if (observed !== 2'b00) $stop;
    inner = b.p;
    inner.drive(1);
    #1;
    if (observed !== 2'b10) $stop;
    outer.drive(1);
    #1;
    if (observed !== 2'b11) $stop;
    outer = b;
    outer.drive(0);
    #1;
    if (observed !== 2'b01) $stop;
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
