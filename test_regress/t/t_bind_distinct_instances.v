// DESCRIPTION: Distinct instance binds collect independent coverage.
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

module leaf(input logic clk, data);
  wire inverse = !data;
endmodule

module monitor(input logic clk, data);
  int high_hits, low_hits;
  always @(posedge clk) begin
    sample_high: cover (data) high_hits++;
    sample_low: cover (!data) low_hits++;
  end
endmodule

interface pin_monitor(input logic a, b);
  wire [1:0] pair = {a, b};
endinterface

module t;
  bit clk, data;
  leaf first(clk, data);
  leaf second(clk, !data);
  bind leaf : first monitor lhs(.*);
  bind leaf : second monitor rhs(.*);

  bind leaf : first monitor shared(.clk(clk), .data(data));
  bind leaf : second monitor shared(.clk(clk), .data(inverse));

  bind leaf : first pin_monitor pins(.a(data), .b(inverse));
  bind leaf : second pin_monitor pins(.b(data), .a(inverse));

  initial begin
    repeat (3) begin
      #1 clk = 1;
      #1 clk = 0;
    end
    data = 1;
    #1 clk = 1;
    #1 clk = 0;
    if (first.lhs.high_hits != 1 || first.lhs.low_hits != 3
        || second.rhs.high_hits != 3 || second.rhs.low_hits != 1) $fatal;
    if (first.shared.high_hits != 1 || first.shared.low_hits != 3
        || second.shared.high_hits != 1 || second.shared.low_hits != 3) $fatal;
    if (first.pins.pair != 2'b10 || second.pins.pair != 2'b10) $fatal;
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
