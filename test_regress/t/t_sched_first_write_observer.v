// DESCRIPTION: A numeric zero written to four-state storage can be its first event.
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0
module t;
  logic [2:0] data;
  logic [2:0] declared = 0;
  bit [2:0] binary_data;
  bit [2:0] data_out, declared_out, binary_out;
  always @(data) data_out = ~data;
  always @(declared) declared_out = ~declared;
  always @(binary_data) binary_out = ~binary_data;
  initial begin
    #1;
    if ({data_out, declared_out, binary_out} !== 9'o000) $fatal(1, "premature");
    data = #3 0;
    declared = 0;
    binary_data = 0;
    #1;
    if ({data_out, declared_out, binary_out} !== 9'o700)
      $fatal(1, "first write %o%o%o", data_out, declared_out, binary_out);
    data = 1;
    declared = 1;
    binary_data = 1;
    #1;
    if ({data_out, declared_out, binary_out} !== 9'o666) $fatal(1, "subsequent change");
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
