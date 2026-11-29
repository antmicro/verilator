// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0
module lane_pair(inout wire [1:0] p, input bit a,b, output wire [1:0] observed);
   assign p[1] = a ? 1'b1 : 1'bz;
   assign p[0] = b ? 1'b0 : 1'bz;
   assign observed = p;
endmodule
module repeated_outputs (
    input bit high_enable, low_enable,
    output tri1 [1:0] pulled,
    output wire [1:0] unpulled
);
  assign pulled[1] = high_enable ? 1'b1 : 1'bz;
  assign pulled[0] = low_enable ? 1'b0 : 1'bz;
  assign unpulled[1] = high_enable ? 1'b1 : 1'bz;
  assign unpulled[0] = low_enable ? 1'b0 : 1'bz;
endmodule

module passive_outputs(output tri1 [1:0] pulled, output wire [1:0] unpulled);
  assign unpulled = 'z;
endmodule

module t;
   tri shared_pin;
   bit a,b;
   wire [1:0] observed;
   wire pulled, unpulled, passive_pull, passive_z;
   bit external_low;
   repeated_outputs outputs(a, b, {pulled, pulled}, {unpulled, unpulled});
   passive_outputs passive({passive_pull, passive_pull}, {passive_z, passive_z});
   assign passive_pull = external_low ? 1'b0 : 1'bz;
   assign passive_z = external_low ? 1'b0 : 1'bz;
   assign pulled = external_low ? 1'b0 : 1'bz;
   assign unpulled = external_low ? 1'b0 : 1'bz;
   lane_pair dut({shared_pin,shared_pin},a,b,observed);
   initial begin
      #1;
      if (pulled !== 1'b1 || unpulled !== 1'bz) $fatal;
      if (passive_pull !== 1'b1 || passive_z !== 1'bz) $fatal;
      a = 1;
      #1;
      if (shared_pin !== 1 || observed !== 3) $fatal;
      if (pulled !== 1'b1 || unpulled !== 1'b1) $fatal;
      a = 0; b = 1;
      #1;
      if (shared_pin !== 0 || observed !== 0) $fatal;
      if (pulled !== 1'b0 || unpulled !== 1'b0) $fatal;
      b = 0;
      #1;
      if (shared_pin !== 1'bz) $fatal;
      if (pulled !== 1'b1 || unpulled !== 1'bz) $fatal;
      external_low = 1;
      #1;
      if (pulled !== 1'b0 || unpulled !== 1'b0) $fatal;
      if (passive_pull !== 1'b0 || passive_z !== 1'b0) $fatal;
      external_low = 0;
      #1;
      if (pulled !== 1'b1 || unpulled !== 1'bz) $fatal;
      if (passive_pull !== 1'b1 || passive_z !== 1'bz) $fatal;
      $display("*-* All Finished *-*");
      $finish;
   end
endmodule
