// DESCRIPTION: Clocked registers with different reset behavior retain their startup values
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

module t;
  bit clk;
  bit [7:0] data;
  bit [7:0] two_state;
  logic [7:0] four_state;

  always_ff @(posedge clk) two_state <= data;
  always_ff @(posedge clk) four_state <= data;

  initial begin
    #1;
    // The test requests all ones for X-initialized storage.
    if (two_state !== 0 || four_state !== '1)
      $fatal(1, "before first clock: bit=%h logic=%h", two_state, four_state);
    data = 8'h35;
    clk = 1;
    #1;
    if (two_state !== 8'h35 || four_state !== 8'h35)
      $fatal(1, "after first clock: bit=%h logic=%h", two_state, four_state);
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
