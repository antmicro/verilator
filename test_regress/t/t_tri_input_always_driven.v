// DESCRIPTION: Verilator: Verilog Test module
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

module resolved(input wire [1:0] d, output wire [2:0] result);
  wire source, mirror;
  alias source = mirror;
  assign source = d[0];
  wand both;
  wor either_one;
  assign both = d[0], both = d[1];
  assign either_one = d[0], either_one = d[1];
  assign result = {mirror, both, either_one};
endmodule

module forward(input wire [1:0] d, output wire [1:0] q);
  assign q = d;
endmodule

module t;
  logic [3:0] data;
  bit enabled;
  wire [1:0] pieces;
  assign pieces[0] = data[0];
  assign pieces[1] = data[1];
  wire [2:0] left_result, right_result;
  resolved left(pieces, left_result);
  resolved right(~data[3:2], right_result);

  // The same forwarder can have both driven and floating actuals.
  wire [1:0] src = enabled ? data[3:2] : 2'bzz;
  wire [1:0] mid, unused_mid;
  forward first(src, mid);
  forward known(data[1:0], unused_mid);
  tri1 [1:0] up, open_up;
  tri0 [1:0] down, open_down;
  forward next_up(mid, up), next_down(mid, down);

  forward empty_up(.d(), .q(open_up)), empty_down(.d(), .q(open_down));

  initial begin
    for (int i = 0; i < 32; ++i) begin
      {enabled, data} = 5'(i);
      #1;
      if (left_result !== {data[0], &data[1:0], |data[1:0]}) $stop;
      if (right_result !== {~data[2], !(|data[3:2]), !(&data[3:2])}) $stop;
      if (up !== (enabled ? data[3:2] : 2'b11)) $stop;
      if (down !== (enabled ? data[3:2] : 2'b00)) $stop;
      if (unused_mid !== data[1:0] || open_up !== 2'b11 || open_down !== 2'b00) $stop;
    end
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
