// DESCRIPTION: Reject function results used as disable soft operands
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

module t;
  typedef int queue_t[$];

  class C;
    rand int value;

    function int limit();
      return 2;
    endfunction

    function queue_t temporary();
      return '{1, 2};
    endfunction

    constraint defaults {
      soft value == 7;
`ifdef SELECT_SIZE
      disable soft temporary().size();
`else
      disable soft limit;
`endif
    }
  endclass

  initial begin
    automatic C c = new;
    if (c.randomize() != 1) $stop;
    $finish;
  end
endmodule
