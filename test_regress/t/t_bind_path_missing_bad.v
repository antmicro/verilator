// DESCRIPTION: Verilator: SystemVerilog regression test
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

module probe;
endmodule
module leaf;
endmodule
module branch;
  for (genvar i = 0; i < 2; i++) begin : leaves
    leaf nested();
  end
endmodule

module t;
  for (genvar i = 0; i < 2; i++) begin : gen_leaf
    leaf inst ();
  end
  branch dut();
  bind dut.leaves[1].nested probe valid();
  bind dut.leaves[3].nested probe invalid();
  bind gen_leaf[3].inst probe p ();
  if (1) bind dut.unknown probe enabled_unknown();
endmodule
