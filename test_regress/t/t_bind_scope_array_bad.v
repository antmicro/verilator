// DESCRIPTION: Verilator: SystemVerilog regression test
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

module probe;
endmodule
module leaf;
endmodule
module t;
  leaf slots[1:0][1:0]();
`ifdef DOTTED_SCOPE
  bind t.slots : slots[0] probe p();
`else
  bind slots[0][1] probe row_col();
  bind slots[1] probe row();
`endif
endmodule
