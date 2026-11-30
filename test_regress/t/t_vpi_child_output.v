// DESCRIPTION: Verilator: VPI deposits on procedural output variables with tristate data
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

module child(input logic clk, input logic [7:0] data, output logic [7:0] q);
  always_ff @(posedge clk) q <= data;
endmodule

module mixed_child(input logic clk, input logic [7:0] data, input logic low,
                   output logic [7:0] q);
  always_ff @(posedge clk) q[7:1] <= data[7:1];
  assign q[0] = low;
endmodule

module array_child #(parameter int L = 2, R = 3)
  (input bit clk, slot, input wire [79:0] d, output logic [79:0] q[L:R]);
  always_ff @(posedge clk) q[slot ? 3 : 2] <= d;
endmodule

// An output with an implicit wire type passes the child ports through to the parent.
module wire_array(input bit clk, input logic [7:0] d, output [7:0] q[2]);
  for (genvar i = 0; i < 2; ++i) begin : gen_child
    child c(clk, d, q[i]);
  end
endmodule

module t;
  import "DPI-C" context function int deposit(input string path, input int value);
  import "DPI-C" context function int deposit_words(input string path, input int start, count);
  bit clk;
  bit enabled = 1;
  logic [7:0] value = 8'h21;
  wire [7:0] sampled_input = enabled ? value : 8'bz;
  wire [7:0] q;
  logic [7:0] parent_sample;
  child dut(clk, sampled_input, q);
  wire [7:0] mixed_q;
  mixed_child mixed_dut(clk, sampled_input, value[0], mixed_q);
  always_ff @(posedge clk) parent_sample <= q;

  wire [79:0] packet = enabled ? {10{value}} : 'z;
  wire [79:0] array_q[2:3], other_q[3:2];
  bit slot;
  array_child array_dut(clk, slot, packet, array_q);
  array_child #(3, 2) other_dut(clk, slot, packet, other_q);
  wire [79:0] pulled = array_q[2];
  assign (weak0, weak1) pulled = '0;
  logic [7:0] lanes[2];
  wire_array forwarded(clk, sampled_input, lanes);

  initial begin
    #1; clk = 1;
    #1; clk = 0;
    if (q !== 8'h21) $fatal(1, "initial child value %h", q);
    if (deposit("t.dut.q", 'h5a) == 0) $fatal(1, "missing child output");
    #1;
    if (q !== 8'h5a) $fatal(1, "parent saw %h after child deposit", q);
    value = 'h33;
    #1; clk = 1;
    #1; clk = 0;
    if (parent_sample !== 'h5a || q !== 'h33)
      $fatal(1, "captured %h after deposit, new child value %h", parent_sample, q);
    enabled = 0;
    #1; clk = 1;
    #1; clk = 0;
    if (q !== 8'bz) $fatal(1, "child failed to propagate a sampled Z");
    enabled = 1;
    #1; clk = 1;
    #1;
    if (q !== 'h33) $fatal(1, "expected driven child output after sampled Z");
    clk = 0;
    if (deposit("t.dut.q", 'ha6) == 0) $fatal(1, "missing child output");
    if (deposit("t.mixed_dut.q", 'ha7) == 0) $fatal(1, "missing mixed output");
    #1;
    if (mixed_q !== 'ha7) $fatal(1, "mixed deposit did not reach parent");
    if (q !== 'ha6) $fatal(1, "second deposit did not reach parent");
    clk = 1;
    #1;
    if (parent_sample !== 'ha6 || q !== 'h33)
      $fatal(1, "same-value HDL assignment failed to replace deposit");
    if (mixed_q !== 'h33) $fatal(1, "same-value HDL slice failed to replace deposit");
    if (lanes[0] !== value || lanes[1] !== value) $fatal(1, "implicit output array");
    clk = 0;
    enabled = 0;
    #1; clk = 1;
    #1; clk = 0;
    if (lanes[0] !== 'z || lanes[1] !== 'z) $fatal(1, "floating implicit output array");
    if (array_dut.q[2] !== 'z || pulled !== '0) $fatal(1, "initial floating word");
    if (deposit("t.array_dut.q[2][64:57]", 'h96) == 0) $fatal(1, "missing array slice");
    #1;
    if (pulled !== (80'h96 << 57) || array_dut.q[2][56:0] !== 'z || other_q[2] !== 'z)
      $fatal(1, "deposit crossed a slice or instance boundary");
    slot = 1;
    #1; clk = 1;
    #1; clk = 0;
    if (pulled !== (80'h96 << 57) || array_q[3] !== 'z) $fatal(1, "sibling write");
    slot = 0;
    #1; clk = 1;
    #1;
    if (pulled !== '0 || array_dut.q[2] !== 'z) $fatal(1, "resampled floating word");
    if (deposit_words("t.array_dut.q", 3, 1) == 0) $fatal(1, "array deposit");
    #1;
    if (array_q[3] !== 80'h765432100f1e2d3ccafe || array_q[2] !== 'z || other_q[3] !== 'z)
      $fatal(1, "single bulk deposit");
    if (deposit_words("t.array_dut.q", 3, 2) == 0) $fatal(1, "wrapped array deposit");
    #1;
    if (array_q[3] !== 80'h765432100f1e2d3ccafe || array_q[2] !== 80'hdcba9876743212340102)
      $fatal(1, "wrapped bulk deposit");
    clk = 0;
    #1; clk = 1;
    #1;
    if (array_q[2] !== 'z || array_q[3] !== 80'h765432100f1e2d3ccafe)
      $fatal(1, "HDL write after bulk deposit");
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
