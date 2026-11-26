// DESCRIPTION: Verilator: Verilog Test module
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 Antmicro
// SPDX-License-Identifier: CC0-1.0

// Which classes get an instance reference: classes in an interface with several instances,
// also through a parent with several instances, nested classes; interface classes,
// covergroups and classes outside the interface get none; classes using only locals,
// parameters and package items

package pkg;
  int count;
  function int bump();
    return ++count;
  endfunction
endpackage

interface ifc;
  int x;
  // Interface classes and covergroups get no instance reference
  interface class I;
    pure virtual function int get();
  endclass
  class C implements I;
    virtual function int get();
      return x;
    endfunction
  endclass
  // Nested class
  class Outer;
    class N;
      function int get();
        return x;
      endfunction
    endclass
    N n = new;
  endclass
  C c = new;
  I i = c;
  Outer o = new;
  covergroup cg;
    coverpoint x;
  endgroup
  cg g = new;
endinterface

// Declared outside the interface
class User;
  virtual ifc vif;
  function int get();
    return vif.c.get() + vif.x;
  endfunction
endclass

interface local_ifc #(
    parameter int W = 4
);
  import pkg::*;
  int x;
  localparam int K = 3;
  // Reads only locals, parameters and package items
  class Pkt;
    int data;
    function int calc();
      int tmp = data * K;
      void'(pkg::bump());
      void'(bump());
      return tmp + W;
    endfunction
  endclass
  Pkt p = new;
endinterface

interface inner (
    input int x
);
  class C;
    function int get();
      return x;  // Input port
    endfunction
  endclass
  C c = new;
endinterface

interface outer;
  int x;
  inner in (.x(x));
endinterface

module t;
  ifc i1 ();
  ifc i2 ();
  virtual ifc v;
  User u1 = new, u2 = new;
  local_ifc l1 (), l2 ();
  virtual local_ifc vl;
  // One inner in each of several parents
  outer o1 (), o2 ();
  virtual outer vo;
  initial begin
    i1.x = 1;
    i2.x = 2;
    u1.vif = i1;
    u2.vif = i2;
    v = i2;
    #1;
    if (i1.c.get() !== 1) $stop;
    if (i2.c.get() !== 2) $stop;
    if (v.c.get() !== 2) $stop;
    if (i1.i.get() !== 1) $stop;
    if (v.i.get() !== 2) $stop;
    if (i1.o.n.get() !== 1) $stop;
    if (v.o.n.get() !== 2) $stop;
    if (u1.get() !== 2) $stop;
    if (u2.get() !== 4) $stop;

    vl = l2;
    vl.p.data = 5;
    if (vl.p.calc() != 19) $stop;
    if (l1.p.calc() != 4) $stop;
    if (pkg::count != 4) $stop;

    o1.x = 1;
    o2.x = 2;
    vo = o2;
    #1;
    if (o1.in.c.get() !== 1) $stop;
    if (o2.in.c.get() !== 2) $stop;
    if (vo.in.c.get() !== 2) $stop;
    o1.x = 11;
    o2.x = 12;
    #1;
    if (o1.in.c.get() !== 11) $stop;
    if (vo.in.c.get() !== 12) $stop;
    $write("*-* All Finished *-*\n");
    $finish;
  end
endmodule
