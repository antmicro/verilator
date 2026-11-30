// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

module child(input wire data, output wand value, output wire high_z);
  assign value = data;
  assign high_z = value === 1'bz;
endmodule

module middle(input wire data, output wire value, high_z);
  child c(.data, .value, .high_z);
endmodule

module t(input wire data, output wire value, high_z);
  middle m(.data, .value, .high_z);
endmodule
