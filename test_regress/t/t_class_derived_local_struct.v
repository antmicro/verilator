// DESCRIPTION: Verilator: Verilog Test module
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 Wilson Snyder
// SPDX-License-Identifier: CC0-1.0

typedef class Derived;
class Base;
  extern function int read_tag(Derived obj);
endclass

class Derived extends Base;
  typedef struct {
    string name;
    int tag;
  } entry_t;
  entry_t entry;
endclass

function int Base::read_tag(Derived obj);
  Derived::entry_t local_entry = obj.entry;
  return local_entry.tag;
endfunction

module t;
  initial begin
    Derived d;
    d = new;
    d.entry = '{"value", 37};
    if (d.read_tag(d) != 37) $stop;
    $write("*-* All Finished *-*\n");
    $finish;
  end
endmodule
