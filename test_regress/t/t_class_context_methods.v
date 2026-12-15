// DESCRIPTION: Verilator: Verilog Test module
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 Antmicro
// SPDX-License-Identifier: CC0-1.0

// Methods of classes in an interface with several instances: inherited and overridden
// methods, super calls, calls between methods, virtual methods through base class handles,
// interface tasks, tasks with timing, constraints on members of the module

package drv_pkg;
  virtual class driver;
    pure virtual task drive(int value);
    pure virtual function int sample();
  endclass
endpackage

interface ifc;
  int x;
  class Base;
    function int base_get();
      return x;
    endfunction
    virtual function int over();
      return x * 10;
    endfunction
  endclass
  class Derived extends Base;
    function int helper(int k);
      int tmp;
      tmp = x + k;
      return tmp;
    endfunction
    function int calls();
      return helper(100);
    endfunction
    virtual function int over();
      return super.over() + 1;
    endfunction
  endclass
  Derived d = new;
  Base b = new;
endinterface

interface bus (
    input logic clk
);
  int data;
  int writes;
  task write(int value);
    data = value;
    ++writes;
  endtask
  class bus_driver extends drv_pkg::driver;
    virtual task drive(int value);
      // Interface task
      write(value);
    endtask
    virtual function int sample();
      return data;
    endfunction
    // Writes after suspensions
    task send(int value);
      @(posedge clk);
      data = value;
      @(posedge clk);
      ++writes;
    endtask
  endclass
  bus_driver drv = new;
  function drv_pkg::driver get_driver();
    return drv;
  endfunction
endinterface

class agent;
  drv_pkg::driver drv;
  virtual bus vif;
  task run(int value);
    drv.drive(value);
  endtask
endclass

// Constraints and inline constraints read lo of the instance
module rand_m;
  int lo;
  class R;
    rand int v;
    rand int arr[3];
    constraint c_range {v inside {[lo : lo + 5]};}
    constraint c_arr {foreach (arr[i]) arr[i] == lo + i;}
    function int pick();
      if (randomize() with {v == lo + 1;} == 0) return -1;
      return v;
    endfunction
  endclass
  R r = new;
  function int top4();
    if (r.randomize() with {v == lo + 4;} == 0) return -1;
    return r.v;
  endfunction
endmodule

module t;
  ifc i1 (), i2 ();
  rand_m r1 (), r2 ();
  virtual ifc v;
  logic clk = 0;
  always #5 clk = ~clk;
  bus b1 (clk), b2 (clk);
  agent a1 = new, a2 = new;
  initial begin
    i1.x = 1;
    i2.x = 2;
    v = i2;
    if (i1.d.base_get() !== 1) $stop;
    if (v.d.base_get() !== 2) $stop;
    if (i1.d.over() !== 11) $stop;
    if (v.d.over() !== 21) $stop;
    if (i1.d.calls() !== 101) $stop;
    if (v.d.calls() !== 102) $stop;
    if (v.b.over() !== 20) $stop;

    // Base class handles to objects of each interface instance
    a1.drv = b1.get_driver();
    a2.drv = b2.get_driver();
    a1.vif = b1;
    a2.vif = b2;
    #1;
    a1.run(10);
    a2.run(20);
    a2.run(21);
    if (b1.data !== 10) $stop;
    if (b1.writes !== 1) $stop;
    if (b2.data !== 21) $stop;
    if (b2.writes !== 2) $stop;
    if (a1.drv.sample() !== 10) $stop;
    if (a2.drv.sample() !== 21) $stop;
    if (a2.vif.drv.sample() !== 21) $stop;
    fork
      b1.drv.send(30);
      b2.drv.send(40);
    join
    if (b1.data !== 30) $stop;
    if (b1.writes !== 2) $stop;
    if (b2.data !== 40) $stop;
    if (b2.writes !== 3) $stop;

    r1.lo = 10;
    r2.lo = 100;
    if (r1.r.randomize() == 0 || r2.r.randomize() == 0) $stop;
    if (r1.r.v < 10 || r1.r.v > 15 || r2.r.v < 100 || r2.r.v > 105) $stop;
    if (r1.r.arr[2] !== 12 || r2.r.arr[2] !== 102) $stop;
    if (r1.top4() !== 14 || r2.top4() !== 104) $stop;
    if (r1.r.pick() !== 11 || r2.r.pick() !== 101) $stop;
    $write("*-* All Finished *-*\n");
    $finish;
  end
endmodule
