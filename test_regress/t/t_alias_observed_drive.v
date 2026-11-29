// DESCRIPTION: Verilator: Drive masks across observed net aliases
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0
module t;
  bit [1:0] data;
  wire [1:0] a, b, c;
  alias a = b = c;
  assign b[0] = data[0];
  wire [1:0] left_net, right_net;
  alias left_net = right_net;
  assign right_net = data;
  wire undriven_a, undriven_b;
  alias undriven_a = undriven_b;
  bit selected;
  bit moving_data;
  wire [1:0] moving_a, moving_b;
  alias moving_a = moving_b;
  assign moving_a[selected] = moving_data;
  wire force_a, force_b;
  alias force_a = force_b;

  initial begin
    for (int i = 0; i < 4; i++) begin
      data = 2'(i);
      #1;
      if (data[0] && (a !== 2'bz1 || c !== 2'bz1)) $fatal(1, "partial alias one");
      if (!data[0] && (a !== 2'bz0 || c !== 2'bz0)) $fatal(1, "partial alias zero");
      if (a[0] !== data[0] || b === 2'bzz) $fatal(1, "partial alias drive");
      if (left_net === 2'bzz || right_net !== data) $fatal(1, "fully driven alias");
      if (undriven_a !== 1'bz || undriven_b !== 1'bz) $fatal(1, "undriven aliases");
    end
    moving_data = 1;
    #1;
    if (moving_b !== 2'bz1) $fatal(1, "low bit driven");
    selected = 1;
    #1;
    if (moving_b !== 2'b1z) $fatal(1, "high bit driven");
    moving_data = 0;
    #1;
    if (moving_a !== 2'b0z) $fatal(1, "driven zero");
    if (force_a !== 1'bz) $fatal(1, "floating before force");
    force force_b = 1'b1;
    #1;
    if (force_a === 1'bz || force_a !== 1'b1) $fatal(1, "force through alias");
    release force_b;
    #1;
    if (force_a !== 1'bz) $fatal(1, "released alias");
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
