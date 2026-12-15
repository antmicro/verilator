// DESCRIPTION: Verilator: Verilog Test module
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 Antmicro
// SPDX-License-Identifier: CC0-1.0

// Statics of classes in a module with several instances: static members and methods, static
// variables of methods, specializations with a class of the module

package pkg;
  class reg_t #(
      type T = int
  );
    static function int call();
      return T::sget();
    endfunction
  endclass
  class counter #(
      type T = int
  );
    static int n;
  endclass
endpackage

package reg_pkg;
  virtual class base_obj;
    pure virtual function int run();
  endclass
  base_obj all[$];
  class registry #(
      type T = int,
      string NAME = ""
  );
    static function void make();
      T t = new;
      all.push_back(t);
    endfunction
    static function T create();
      T t = new;
      return t;
    endfunction
  endclass
  class holder #(
      type T = int
  );
    T t;
    function new();
      t = new;
    endfunction
    function int get();
      return t.get();
    endfunction
  endclass
endpackage

module single;
  class C;
    static int n;
    static function int sget();
      return n + 1;
    endfunction
  endclass
  C c = new;
endmodule

interface ifc;
  int x;
  virtual class A;
    static int an;
    pure virtual function int f();
  endclass
  class C extends A;
    static int n = 7;
    static function int sget();
      return n + x;
    endfunction
    static function int twice(int a);
      return a * 2;
    endfunction
    function int get();
      return n + C::n + this.n + sget() + C::sget();
    endfunction
    function void inc();
      n++;
    endfunction
    function int f();
      return an;
    endfunction
    function int peek(C o);
      return o.n;
    endfunction
    local static int ln;
    // Uses a local static
    static function int lnext();
      return ++ln;
    endfunction
    // Static variable of a method
    function int bump();
      static int cnt = 10;
      cnt++;
      return cnt;
    endfunction
  endclass
  C c = new;
  function void setn(int a);
    C::n = a;
    A::an = C::twice(a) * 5;
  endfunction
  function int getn();
    return C::sget();
  endfunction
  function int getan();
    return c.f();
  endfunction
  function int getpeek();
    return c.peek(c);
  endfunction
  function int getcall();
    return pkg::reg_t#(C)::call();
  endfunction
  // Specialized with a queue of the class
  typedef C cq_t[$];
  function int count();
    return ++pkg::counter#(cq_t)::n;
  endfunction
endinterface

module agent;
  int cfg;
  class D;
    static function int sget();
      return cfg;
    endfunction
  endclass
  class drv extends reg_pkg::base_obj;
    virtual function int run();
      return cfg;
    endfunction
  endclass
  class outer;
    class mon extends reg_pkg::base_obj;
      virtual function int run();
        return cfg * 2;
      endfunction
    endclass
  endclass
  // Constructed by the package class, once in each instance of agent
  typedef reg_pkg::registry#(drv, "drv") drv_reg;
  typedef reg_pkg::registry#(outer::mon, "mon") mon_reg;
  initial begin
    #1;
    drv_reg::make();
    mon_reg::make();
  end
endmodule

interface reg_ifc;
  int x;
  class C;
    function int get();
      return x;
    endfunction
  endclass
  typedef reg_pkg::registry#(C) reg_t;
  function int create_get();
    return reg_t::create().get();
  endfunction
  // Nested specialization: holder#(C) constructs C, the outer holder constructs holder#(C)
  reg_pkg::holder #(reg_pkg::holder #(C)) h;
  function int nested_get();
    h = new;
    return h.get();
  endfunction
endinterface

// Same name and static member as E in the generate block and in class F
module gen_static;
  class E;
    static int n = 1;
  endclass
  E e = new;
  if (1) begin : g
    class E;
      static int n = 2;
    endclass
    E e = new;
  end
  class F;
    class E;
      static int n = 3;
    endclass
  endclass
  function int fen();
    return F::E::n;
  endfunction
endmodule

module t;
  int top_cfg = 7;
  class my_test extends reg_pkg::base_obj;
    virtual function int run();
      return top_cfg;
    endfunction
  endclass
  // One instance: needs no instance reference
  typedef reg_pkg::registry#(my_test, "my_test") test_reg;
  // With one instance, statics stay members of the class
  single u ();
  ifc i1 (), i2 ();
  agent a1 (), a2 ();
  reg_ifc r1 (), r2 ();
  gen_static gs1 (), gs2 ();
  virtual ifc v;
  initial begin
    u.c.n = 5;
    if (u.c.n != 5) $stop;
    if (u.c.sget() != 6) $stop;
    v = i2;
    i1.x = 100;
    i2.x = 200;
    if (i1.c.n != 7) $stop;
    if (v.c.n != 7) $stop;
    // Each instance has its own C::n and A::an
    i1.setn(1);
    v.setn(2);
    if (i1.getn() != 101) $stop;
    if (i2.getn() != 202) $stop;
    if (i1.c.get() != 1 + 1 + 1 + 101 + 101) $stop;
    if (v.c.get() != 2 + 2 + 2 + 202 + 202) $stop;
    if (i1.getan() != 10) $stop;
    if (v.getan() != 20) $stop;
    // A package class specialized with the class calls its static method
    if (i1.getcall() != 101) $stop;
    if (v.getcall() != 202) $stop;
    if (i1.getpeek() != 1) $stop;
    if (v.getpeek() != 2) $stop;
    if (v.c.sget() != 202) $stop;
    // Static method through the instance
    if (i1.C::sget() != 101) $stop;
    if (i2.C::sget() != 202) $stop;
    if (i1.C::lnext() != 1 || i1.C::lnext() != 2 || i2.C::lnext() != 1) $stop;
    a1.cfg = 3;
    a2.cfg = 4;
    if (a1.D::sget() != 3) $stop;
    if (a2.D::sget() != 4) $stop;
    // Through a handle
    i1.c.n = 5;
    if (i1.c.n != 5) $stop;
    if (i1.getn() != 105) $stop;
    if (v.getn() != 202) $stop;
    i1.c.inc();
    if (i1.c.n != 6) $stop;
    if (v.c.n != 2) $stop;
    // Each instance has its own static variables of methods and specializations
    if (i1.c.bump() != 11) $stop;
    if (i1.c.bump() != 12) $stop;
    if (v.c.bump() != 11) $stop;
    if (i1.count() != 1) $stop;
    if (i1.count() != 2) $stop;
    if (v.count() != 1) $stop;
    // Generate block class with the same name
    gs2.e.n = 5;
    gs2.g.e.n = 6;
    if (gs1.e.n != 1 || gs1.g.e.n != 2) $stop;
    if (gs2.e.n != 5 || gs2.g.e.n != 6) $stop;
    if (gs1.fen() != 3 || gs2.fen() != 3) $stop;
    // Package class specialized with classes of the module constructs them
    a1.cfg = 11;
    a2.cfg = 22;
    test_reg::make();
    #2;
    // my_test, then drv and mon of a1 and a2
    if (reg_pkg::all[0].run() != 7) $stop;
    if (reg_pkg::all[1].run() != 11) $stop;
    if (reg_pkg::all[2].run() != 22) $stop;
    if (reg_pkg::all[3].run() != 22) $stop;
    if (reg_pkg::all[4].run() != 44) $stop;
    r1.x = 1;
    r2.x = 2;
    // Static method of a specialization with C of each instance
    if (r1.create_get() != 1) $stop;
    if (r2.create_get() != 2) $stop;
    if (r1.nested_get() != 1) $stop;
    if (r2.nested_get() != 2) $stop;
    $write("*-* All Finished *-*\n");
    $finish;
  end
endmodule
