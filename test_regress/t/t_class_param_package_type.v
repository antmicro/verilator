// DESCRIPTION: Verilator: Verilog Test module
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 Wilson Snyder
// SPDX-License-Identifier: CC0-1.0

// verilog_format: off
`define stop $stop
`define checkd(gotv,expv) do if ((gotv) !== (expv)) begin $write("%%Error: %s:%0d:  got=%0d exp=%0d\n", `__FILE__,`__LINE__, (gotv), (expv)); `stop; end while(0);
// verilog_format: on

// Factories for same-named classes in different packages must remain distinct,
// while an alias of either class must reuse its specialization and static state.
package factories;
  class maker #(
      type T
  );
    static int count;
    static function T make();
      T obj = new;
      ++count;
      return obj;
    endfunction
  endclass
endpackage

package first_pkg;
  class item #(
      int Value
  );
    int first = Value + 5;
  endclass
endpackage

package second_pkg;
  class item #(
      int Value
  );
    int second = Value + 27;
  endclass
endpackage

module t;
  typedef first_pkg::item#(7) first_item;
  typedef second_pkg::item#(7) second_item;
  typedef factories::maker#(first_item) first_factory;
  typedef factories::maker#(second_item) second_factory;
  typedef factories::maker#(first_pkg::item#(7)) alias_factory;
  // Static factory state follows each elaborated declaration of item.
  for (genvar i = 0; i < 3; ++i) begin : lane
    if (i == 1) begin : selected
      class item #(int Value);
        function int tag();
          return Value + 20;
        endfunction
      endclass
      typedef item#(7) local_item;
      typedef factories::maker#(local_item) local_factory;
      function automatic int next_tag();
        local_item obj = local_factory::make();
        return obj.tag() + local_factory::count;
      endfunction
    end else begin : selected
      class item #(int Value);
        function int tag();
          return Value + 80;
        endfunction
      endclass
      typedef item#(7) local_item;
      typedef factories::maker#(local_item) local_factory;
      function automatic int next_tag();
        local_item obj = local_factory::make();
        return obj.tag() + local_factory::count;
      endfunction
    end
  end

  initial begin
    first_item a;
    second_item b;
    a = first_factory::make();
    b = second_factory::make();
    `checkd(a.first, 12);
    `checkd(b.second, 34);
    `checkd(alias_factory::count, 1);
    `checkd(second_factory::count, 1);
    for (int n = 1; n <= 2; ++n) begin
      int first, second, third;
      first = lane[0].selected.next_tag();
      second = lane[1].selected.next_tag();
      third = lane[2].selected.next_tag();
      `checkd(first, 87 + n);
      `checkd(second, 27 + n);
      `checkd(third, 87 + n);
    end
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
