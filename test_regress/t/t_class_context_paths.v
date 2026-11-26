// DESCRIPTION: Verilator: Verilog Test module
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 Antmicro
// SPDX-License-Identifier: CC0-1.0

// References from a class in a module with several instances to its instance: generate
// blocks and loops, cells, ports and modports, from instances at several depths

interface ifc;
  int v;
  int w;
  function int getv();
    return v;
  endfunction
  modport mp(input v, output w, import getv);
endinterface

module holder;
  ifc concrete ();
endmodule

module sub;
  int z;
  if (1) begin : h
    int w;
  end
  // Bound too, as sub has several instances
  class S;
  endclass
  function int getz();
    return z;
  endfunction
endmodule

// Generate blocks and cells
module gen_m;
  int x;
  sub s ();
  sub sa[1:0] ();
  if (1) begin : g
    int y;
    int y2;
    always_comb y2 = 2 * y;
    function int gety();
      return y;
    endfunction
    // Declared in the generate block
    class D;
      function int get();
        return 10 * x + y;
      endfunction
      // Function of the generate block
      function int getf();
        return gety();
      endfunction
    endclass
    D d = new;
  end
  for (genvar i = 0; i < 2; ++i) begin : f
    int z = i;
  end
  class C;
    // Generate block and generate loop members
    function int get();
      return g.y2 + f[1].z;
    endfunction
    function void set(int a);
      g.y = a;
    endfunction
    // Generate block function, members of a cell and its generate block
    function int getgf();
      return g.gety();
    endfunction
    function int getsub();
      return s.h.w + sa[1].z + s.getz();
    endfunction
  endclass
  C c = new;
endmodule

// Ports, modports and interface cells
module port_m (
    ifc p,
    ifc.mp q
);
  holder child ();
  ifc direct ();
  if (1) begin : g
    ifc inblk ();
  end
  class C;
    function int get();
      return p.v;
    endfunction
    // Through a modport
    function int getq();
      return q.v;
    endfunction
    function void set(int a);
      p.w = a;
      q.w = a + 1;
    endfunction
    // Function of the interface
    function int getf();
      return p.getv();
    endfunction
    // Interface instance in a child module
    function virtual ifc getc();
      return child.concrete;
    endfunction
    function virtual ifc getd();
      return direct;
    endfunction
    function virtual ifc getg();
      return g.inblk;
    endfunction
  endclass
  C c = new;
endmodule

// Cells of cells
module grandchild;
  int y;
endmodule

module child;
  int y;
  int doubled;
  // A class write to y must trigger this logic
  always_comb doubled = 2 * y;
  grandchild gc ();
endmodule

module depth_m;
  child ch ();
  class Reader;
    function int get();
      return ch.y;
    endfunction
    function int get_grandchild();
      return ch.gc.y;
    endfunction
    function int get_doubled();
      return ch.doubled;
    endfunction
    function void set(int a);
      ch.y = a;
    endfunction
  endclass
  Reader r = new;
endmodule

module wrap;
  depth_m o ();
endmodule

module t;
  gen_m m1 (), m2 ();
  ifc i1 (), i2 (), j1 (), j2 ();
  port_m u1 (
      .p(i1),
      .q(j1)
  );
  port_m u2 (
      .p(i2),
      .q(j2)
  );
  virtual ifc vc;
  // Instances of depth_m at different depths
  depth_m o1 ();
  wrap w ();
  initial begin
    // Generate blocks and cells
    m1.c.set(3);
    m2.c.set(4);
    m1.x = 1;
    m2.x = 2;
    m1.s.z = 10;
    m2.s.z = 20;
    m1.s.h.w = 100;
    m2.s.h.w = 200;
    m1.sa[1].z = 1000;
    m2.sa[1].z = 2000;
    #1;
    if (m1.c.getgf() != 3) $stop;
    if (m2.c.getgf() != 4) $stop;
    if (m1.c.getsub() != 1110) $stop;
    if (m2.c.getsub() != 2220) $stop;
    if (m1.c.get() != 7) $stop;
    if (m2.c.get() != 9) $stop;
    if (m1.g.d.get() != 13) $stop;
    if (m2.g.d.get() != 24) $stop;
    if (m1.g.d.getf() != 3) $stop;
    if (m2.g.d.getf() != 4) $stop;

    // Ports, modports and interface cells
    u1.child.concrete.v = 5;
    u2.child.concrete.v = 6;
    u1.direct.v = 7;
    u2.direct.v = 8;
    u1.g.inblk.v = 9;
    u2.g.inblk.v = 10;
    i1.v = 1;
    i2.v = 2;
    j1.v = 3;
    j2.v = 4;
    #1;
    if (u1.c.get() != 1) $stop;
    if (u2.c.get() != 2) $stop;
    if (u1.c.getq() != 3) $stop;
    if (u2.c.getq() != 4) $stop;
    u1.c.set(10);
    u2.c.set(20);
    if (i1.w != 10) $stop;
    if (i2.w != 20) $stop;
    if (j1.w != 11) $stop;
    if (j2.w != 21) $stop;
    if (u1.c.getf() != 1) $stop;
    if (u2.c.getf() != 2) $stop;
    vc = u1.c.getc();
    if (vc.v != 5) $stop;
    vc = u2.c.getc();
    if (vc.v != 6) $stop;
    vc = u1.c.getd();
    if (vc.v != 7) $stop;
    vc = u2.c.getd();
    if (vc.v != 8) $stop;
    vc = u1.c.getg();
    if (vc.v != 9) $stop;
    vc = u2.c.getg();
    if (vc.v != 10) $stop;

    // Cells of cells, at different depths
    o1.ch.y = 1;
    w.o.ch.y = 2;
    o1.ch.gc.y = 11;
    w.o.ch.gc.y = 12;
    #1;
    if (o1.r.get() != 1) $stop;
    if (w.o.r.get() != 2) $stop;
    if (o1.r.get_grandchild() != 11) $stop;
    if (w.o.r.get_grandchild() != 12) $stop;
    o1.r.set(3);
    w.o.r.set(4);
    #1;
    if (o1.ch.doubled != 6) $stop;
    if (w.o.r.get_doubled() != 8) $stop;
    $write("*-* All Finished *-*\n");
    $finish;
  end
endmodule
