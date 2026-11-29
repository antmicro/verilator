// DESCRIPTION: Verilator: Startup and independent writers of fixed array elements
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

module t(input wire [7:0] data);
  bit [7:0] cells[2];
  bit [7:0] sampled;
  assign cells[1] = data;
  always @* begin
    sampled = cells[1];
    cells[0] = ~sampled;
  end
  bit [7:0] in_value;
  bit [7:0] source;
  bit [7:0] a[4];
  bit [7:0] from_input;
  bit [7:0] from_storage;
  wire [7:0] input_net = in_value;
  assign a[1] = input_net;
  always @* begin
    from_input = a[1];
    a[0] = source ^ 8'h35;
    from_storage = a[0];
  end
  bit [7:0] overlap[2];
  bit index;
  bit [7:0] value;
  always @* overlap[index] = value;
  initial begin
    #1;
    if (cells[0] !== 0) $fatal(1, "quiet input changed stored output");
    in_value = 8'h24;
    #1;
    if (from_input !== 8'h24 || from_storage !== 8'h35) $fatal(1,"input update");
    source = 8'h63;
    #1;
    if (from_storage !== 8'h56) $fatal(1,"stored update");
    value = 8'h81;
    #1;
    if (overlap[0] !== 8'h81) $fatal(1,"dynamic low");
    overlap[0] = 8'h42;
    #1;
    if (overlap[0] !== 8'h42) $fatal(1,"overlap overwritten");
    index = 1;
    #1;
    if (overlap[0] !== 8'h42 || overlap[1] !== 8'h81) $fatal(1,"dynamic high");
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
