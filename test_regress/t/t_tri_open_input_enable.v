// DESCRIPTION: Verilator: Preserve floating input bits through port connections
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 Wilson Snyder
// SPDX-License-Identifier: CC0-1.0

module route (
    input wire [3:0] i = 4'ha,
    input wire select_i,
    output logic [3:0] selected_o,
    output logic [3:0] swapped_o,
    output logic [3:0] sum_o
);
  assign selected_o = select_i ? i : 4'h5;
  assign swapped_o = {i[1:0], i[3:2]};
  assign sum_o = i + 4'd1;
endmodule

module t;
  logic select_i;
  logic [3:0] drive;
  logic [3:0] open_selected, open_swapped, open_sum;
  logic [3:0] mixed_swapped, zero_swapped, dynamic_swapped, default_selected;

  route open_inst (.select_i(select_i), .i(), .selected_o(open_selected), .swapped_o(open_swapped), .sum_o(open_sum));
  route mixed_inst (.select_i(select_i), .i(4'b10z1), .selected_o(), .swapped_o(mixed_swapped), .sum_o());
  route zero_inst (.select_i(select_i), .i(4'h0), .selected_o(), .swapped_o(zero_swapped), .sum_o());
  route dynamic_inst (.select_i(select_i), .i(drive), .selected_o(), .swapped_o(dynamic_swapped), .sum_o());
  route default_inst (.select_i(select_i), .selected_o(default_selected), .swapped_o(), .sum_o());

  initial begin
    select_i = 1'b0;
    drive = 4'h1;
    #1;
    if (open_selected !== 4'h5 || open_swapped !== 4'bz) $stop;
    if (mixed_swapped !== 4'bz110 || mixed_swapped[0] === 1'bz) $stop;
    if (zero_swapped !== 4'h0 || zero_swapped === 4'bz) $stop;
    if (dynamic_swapped !== 4'h4 || default_selected !== 4'h5) $stop;
    for (int bitno = 0; bitno < 4; ++bitno) begin
      if (open_sum[bitno] === 1'bz) $stop;
    end
    select_i = 1'b1;
    drive = 4'h7;
    #1;
    if (dynamic_swapped !== 4'hd || open_selected !== 4'bz || default_selected !== 4'ha) $stop;
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
