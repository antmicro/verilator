// DESCRIPTION: Verilator: SystemVerilog regression test
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

package pkg;
  class store;
    int values[$];
    virtual function void notify();
      values.delete();
    endfunction
  endclass
  class reporter;
    virtual function void notify();
    endfunction
  endclass
  class listener extends reporter;
    int count;
    function void notify();
      count++;
    endfunction
  endclass
  reporter sink;
  int calls;
  function automatic void update(ref int value);
    calls++;
    sink.notify();
    value++;
  endfunction
endpackage
module t;
  import pkg::*;
  initial begin
    automatic store data = new;
    automatic listener handler = new;
    sink = handler;
    data.values = '{3};
    update(data.values[0]);
    if (calls != 1 || handler.count != 1 || data.values[0] != 4) $fatal;
    data.notify();
    if (data.values.size() != 0) $fatal;
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
