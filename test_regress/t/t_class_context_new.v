// DESCRIPTION: Verilator: Verilog Test module
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 Antmicro
// SPDX-License-Identifier: CC0-1.0

// Construction of classes in a module with several instances: 'new' through hierarchical
// paths, virtual interfaces and interface ports, constructor chains, initializers, copies,
// 'new' of other classes in a class of the module

interface ifc;
  int x;
  class C;
    function int get();
      return x;
    endfunction
  endclass
  C c;
endinterface

module leaf;
  int x;
  class C;
    function int get();
      return x;
    endfunction
  endclass
  C c;
endmodule

module mid;
  leaf l ();
endmodule

module consumer (
    ifc p
);
  initial p.c = new;  // Constructed in the interface on the port
  function int get();
    return p.c.get();
  endfunction
endmodule

// Constructor chain and initializers
interface ctor_ifc;
  int x;
  int ctors;
  class Base;
    int b;
    int init = x + 100;  // Initializer reads x
    function new(int arg);
      b = arg + x;
      ++ctors;
    endfunction
  endclass
  class Derived extends Base;
    int y = x;
    int z;
    function new(int arg);
      super.new(arg + x);
      z = y + init;
    endfunction
  endclass
  Derived d;
  Base b;
  function void make();
    b = new(3);
  endfunction
endinterface

// Declared outside the module
virtual class Ext;
  int seen;
  function new();
    seen = get();  // Virtual call, reads x of the instance
  endfunction
  pure virtual function int get();
endclass

module ext_m;
  int x;
  class D extends Ext;
    function int get();
      return x;
    endfunction
  endclass
  D d;
  function void make();
    d = new;
  endfunction
endmodule

class Plain;
  int k = 3;
endclass

module reader_m;
  int y;
  int y1;
  assign y1 = y + 1;
  class Reader;
    int at_new;
    Plain p = new;  // Classes without the instance
    mailbox #(int) mb;
    function new();
      at_new = get();  // Reads the instance before the constructor body
      mb = new;
    endfunction
    function int get();
      return y;
    endfunction
    function int get1();
      return y1;  // Read only by the class
    endfunction
  endclass
  Reader r;
  Reader copied;
  // Out-of-block constructor
  class Proto;
    int v;
    extern function new(int a = 1);
  endclass
  function Proto::new(int a = 1);
    v = a + y;
  endfunction
  Proto pr;
endmodule

module t;
  mid a (), b ();
  ifc i1 (), i2 (), i3 (), i4 (), i5 (), i6 ();
  consumer u1 (i5), u2 (i6);
  virtual ifc v;
  virtual ifc vs[2];
  ctor_ifc c1 (), c2 ();
  virtual ctor_ifc vc;
  ext_m e1 (), e2 ();
  reader_m r1 (), r2 ();
  initial begin
    a.l.x = 1;
    b.l.x = 2;
    // Through a hierarchical path
    a.l.c = new;
    b.l.c = new;
    if (a.l.c.get() != 1) $stop;
    if (b.l.c.get() != 2) $stop;
    i1.x = 11;
    i2.x = 12;
    i3.x = 13;
    i4.x = 14;
    // Through a virtual interface
    v = i2;
    v.c = new;
    if (i2.c.get() != 12) $stop;
    v = i1;
    v.c = new;
    if (i1.c.get() != 11) $stop;
    // Through elements of an array of virtual interfaces
    vs[0] = i3;
    vs[1] = i4;
    vs[1].c = new;
    vs[0].c = new;
    if (i3.c.get() != 13) $stop;
    if (i4.c.get() != 14) $stop;
    // Through an interface port
    i5.x = 15;
    i6.x = 16;
    #1;
    if (u1.get() != 15) $stop;
    if (u2.get() != 16) $stop;

    // Constructor chain and initializers
    c1.x = 1;
    c2.x = 2;
    c1.d = new(5);
    c2.d = new(6);
    c1.make();
    c2.make();
    vc = c2;
    // b = arg + 2 * x
    if (c1.d.b !== 7) $stop;
    if (vc.d.b !== 10) $stop;
    if (c1.ctors !== 2) $stop;
    if (vc.ctors !== 2) $stop;
    if (c1.b.b !== 4) $stop;
    if (c1.d.init !== 101) $stop;
    if (vc.d.init !== 102) $stop;
    if (c1.d.y !== 1) $stop;
    if (vc.d.y !== 2) $stop;
    if (c1.d.z !== 102) $stop;
    if (vc.d.z !== 104) $stop;
    // Virtual call from the constructor of a base class outside the module
    e1.x = 1;
    e2.x = 2;
    e1.make();
    e2.make();
    if (e1.d.seen !== 1) $stop;
    if (e2.d.seen !== 2) $stop;

    // Constructor reading the instance, shallow copy
    r1.y = 1;
    r2.y = 2;
    r1.r = new;
    r2.r = new;
    if (r1.r.at_new != 1) $stop;
    if (r2.r.at_new != 2) $stop;
    if (r1.r.p.k != 3) $stop;
    void'(r1.r.mb.try_put(4));
    if (r1.r.mb.num() != 1 || r2.r.mb.num() != 0) $stop;
    #1;
    if (r1.r.get1() != 2 || r2.r.get1() != 3) $stop;
    // A shallow copy refers to the same instance
    r1.copied = new r1.r;
    r1.y = 5;
    if (r1.copied.get() != 5) $stop;
    if (r1.copied.at_new != 1) $stop;
    if (r2.r.get() != 2) $stop;
    // Out-of-block constructor, %p shows no instance reference
    r1.pr = new(10);
    r2.pr = new;
    if (r1.pr.v != 15 || r2.pr.v != 3) $stop;
    if ($sformatf("%p", r1.pr) != "'{v:'hf}") $stop;
    $write("*-* All Finished *-*\n");
    $finish;
  end
endmodule
