// DESCRIPTION: Preserve per-bit Z on passive input connections
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

module sensor(input wire [3:0] p, output wire [3:0] floating);
  for (genvar i = 0; i < 4; ++i) assign floating[i] = p[i] === 1'bz;
endmodule

module channel(input wire [3:0] pads, input bit [1:0] index, input bit choose,
               input wire [3:0] external_data,
               output wire [3:0] whole, parts, reordered, selected, dynamic_bits,
                                 repeated_bits, inverted, sum, top_expr, sign_ext, zero_ext);
  sensor a(pads, whole);
  sensor b({pads[3:2], pads[1:0]}, parts);
  sensor c({pads[0], pads[3], pads[1], pads[2]}, reordered);
  sensor d(choose ? pads : 4'bz01z, selected);
  sensor e({pads[index], pads[2], pads[index], 1'bz}, dynamic_bits);
  sensor f({2{pads[2:1]}}, repeated_bits);
  sensor g(~pads, inverted);
  sensor h(pads + 4'd1, sum);
  sensor j(4'($signed(pads[1:0])), sign_ext);
  sensor k(4'($unsigned(pads[1:0])), zero_ext);
  sensor i(choose ? (external_data + 4'd1) : 4'bzz10, top_expr);
endmodule

module t(input wire [3:0] external_data);
  bit [3:0] enable, value;
  bit choose;
  bit [1:0] index;
  tri [3:0] pads;
  for (genvar i = 0; i < 4; ++i) assign pads[i] = enable[i] ? value[i] : 1'bz;
  wire [3:0] whole, parts, reordered, selected, dynamic_bits, repeated_bits, inverted, sum, top_expr;
  wire [3:0] sign_ext, zero_ext;
  wire [3:0] primary_z;
  sensor primary_monitor(external_data, primary_z);
  channel dut(pads, index, choose, external_data,
              whole, parts, reordered, selected, dynamic_bits, repeated_bits, inverted, sum, top_expr, sign_ext, zero_ext);

  wire [3:0] and_z, or_z;
  sensor bit_and(pads & value, and_z);
  sensor bit_or(pads | value, or_z);

  // The primitives come after the consumer. Drive resolution is independent of declaration order.
  tri [1:0] pulled;
  wire [3:0] pulls;
  sensor pull_monitor({pulled[0], pulled[1], pads[2], pads[0]}, pulls);
  pullup(pulled[0]);
  pulldown(pulled[1]);

  task automatic check;
    bit [3:0] z_mask;
    z_mask = ~enable;
    if (whole !== z_mask || parts !== z_mask) $fatal(1, "whole or part select");
    if (reordered !== {z_mask[0], z_mask[3], z_mask[1], z_mask[2]}) $fatal(1, "concat");
    if (selected !== (choose ? z_mask : 4'b1001)) $fatal(1, "conditional");
    if (dynamic_bits !== {z_mask[index], z_mask[2], z_mask[index], 1'b1}) $fatal(1, "index");
    if (repeated_bits !== {2{z_mask[2:1]}}) $fatal(1, "replication");
    if (inverted !== 0 || sum !== 0 || and_z !== 0 || or_z !== 0) $fatal(1, "logic result");
    if (sign_ext !== {{2{z_mask[1]}}, z_mask[1:0]}) $fatal(1, "sign extension");
    if (zero_ext !== {2'b0, z_mask[1:0]}) $fatal(1, "zero extension");
    if (primary_z !== 0) $fatal(1, "driven primary input");
    if (top_expr !== (choose ? 4'b0000 : 4'b1100)) $fatal(1, "primary input expression");
    if (pulls !== {2'b0, z_mask[2], z_mask[0]}) $fatal(1, "pulls");
  endtask

  initial begin
    force external_data = 4'b0101;
    enable = '1;
    value = '1;
    #1; check;
    enable = 4'b1010;
    value = 4'b0110;
    choose = 1;
    index = 1;
    #1; check;
    force external_data = 4'b1010;
    enable = 4'b0101;
    value = 4'b0100;
    index = 2;
    #1; check;
    enable = 0;
    choose = 0;
    index = 3;
    #1; check;
    release external_data;
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
