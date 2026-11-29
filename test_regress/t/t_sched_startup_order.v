// DESCRIPTION: Check initialization after an untimed output statement and after an inactive-region delay.
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0
module startup_decoder(input logic [3:0] sel, output logic [3:0] value);
  /* verilator lint_off LATCH */
  always @* begin
    case (sel)
      0: value = 5;
      1: value = 9;
      default: ;
    endcase
  end
endmodule

module t;
  logic [5:0] first_index, delta_index;
  logic [3:0] first_value, delta_value;
  startup_decoder first(first_index[3:0], first_value);
  startup_decoder delta(delta_index[3:0], delta_value);
  initial begin
    $display("setting first_index");
    first_index = 0;
  end
  initial begin
    #0;
    delta_index = 0;
  end
  initial begin
    #1;
    $display("startup values %h %h", first_value, delta_value);
    if ({first_value, delta_value} !== 8'h55) $stop;
    first_index = 6'h21;
    delta_index = 6'h31;
    #1;
    if ({first_value, delta_value} !== 8'h99) $stop;
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
