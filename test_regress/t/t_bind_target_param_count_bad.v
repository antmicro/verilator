// DESCRIPTION: Bind parameters do not extend the parameter list of other instances
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

module probe;
endmodule
module leaf;
endmodule
module wrapper #(parameter int Mode = 0);
  leaf target();
endmodule
module t;
  wrapper chosen();
  wrapper #(3) valid();
  wrapper #(3, 1) extra();
  leaf #(1) extra_leaf();
  bind chosen.target probe observer();
endmodule
