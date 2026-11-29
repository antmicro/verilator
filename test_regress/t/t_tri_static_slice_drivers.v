// DESCRIPTION: Verilator: Resolve overlapping and disjoint continuous slice drivers
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

module t(output wire [66:0] plain, output tri1 [8:0] pulled, output wire [8:0] overlap);
  bit [3:0] active;
  bit [66:0] data;
  // Source order deliberately differs from bit order.
  assign plain[34:30] = active[2] ? data[34:30] : 5'bz;
  assign plain[2:0]   = active[0] ? data[2:0]   : 3'bz;
  assign plain[65:63] = active[3] ? data[65:63] : 3'bz;
  assign plain[6:4]   = active[1] ? data[6:4]   : 3'bz;
  assign pulled[8:5]  = active[1] ? data[8:5] : 4'bz;
  assign pulled[2:0]  = active[0] ? data[2:0] : 3'bz;
  assign overlap[6:2] = active[2] ? data[6:2] : 5'bz;
  assign overlap[4:3] = active[3] ? data[4:3] : 2'bz;

  initial begin
    for (int n = 0; n < 128; ++n) begin
      active = 4'(n);
      data = {3'(~n), 32'(32'h63bd2179 * (n + 1)), 32'(32'h357adc11 * (n + 1))};
      #1;
      for (int i = 0; i < 67; ++i) begin
        bit drive_bit;
        drive_bit = (i <= 2 && active[0]) || (i >= 4 && i <= 6 && active[1])
                    || (i >= 30 && i <= 34 && active[2]) || (i >= 63 && i <= 65 && active[3]);
        if (drive_bit) begin
          if (plain[i] !== data[i]) $fatal(1, "plain data %0d %0d", n, i);
        end else if (plain[i] !== 1'bz) $fatal(1, "plain Z %0d %0d", n, i);
      end
      for (int i = 0; i < 9; ++i) begin
        bit primary, secondary, enabled;
        enabled = (i <= 2 && active[0]) || (i >= 5 && active[1]);
        if (pulled[i] !== (enabled ? data[i] : 1'b1)) $fatal(1, "pull %0d %0d", n, i);
        primary = i >= 2 && i <= 6 && active[2];
        secondary = i >= 3 && i <= 4 && active[3];
        if (primary || secondary) begin
          if (overlap[i] !== data[i]) $fatal(1, "overlap %0d %0d", n, i);
        end else if (overlap[i] !== 1'bz) $fatal(1, "overlap Z %0d %0d", n, i);
      end
    end
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
