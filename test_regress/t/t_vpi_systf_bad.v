// DESCRIPTION: Verilator: Verilog Test module
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

module t;
  class C;
  endclass
  C obj;
  int result;
  initial begin
`ifdef BAD_LINK
    result = $check_args(1);
`elsif BAD_WIDTH
    result = int'($zero_width());
    $check_args(obj);
`else
    result = $check_vpi_errors(7);
    if (result != 1) $stop;
    $display("*-* All Finished *-*");
    $finish;
`endif
  end
endmodule
