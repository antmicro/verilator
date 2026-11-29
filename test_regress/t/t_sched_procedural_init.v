// DESCRIPTION: Check first-change scheduling for procedural and static initialization.
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0
module decoder(input logic [7:0] sel, output logic [9:0] value);
  /* verilator lint_off LATCH */
  always @* begin
    case (sel)
      8'h00: value = 10'h001;
      8'hff: value = 10'h114;
      default: ;
    endcase
  end
endmodule

module t;
  reg [2:0] initialized;
  reg [2:0] delayed;
  reg [2:0] declared = 0;
  bit [2:0] two_state;
  bit [2:0] a, b, c, d;
  always @(initialized) a = ~initialized;
  always @(delayed) b = ~delayed;
  always @(declared) c = ~declared;
  always @(two_state) d = ~two_state;
  initial initialized = 0;
  initial declared = 0;
  initial two_state = 0;
  logic [9:0] index;
  logic [9:0] decoded;
  decoder u_decoder(index[7:0], decoded);
  initial index = 0;
  bit gate;
  logic [2:0] delayed_rhs, after_delay, edge_rhs, after_edge;
  bit [2:0] delay_seen, delay_next, edge_seen, edge_next;
  always @(delayed_rhs) delay_seen = ~delayed_rhs;
  always @(after_delay) delay_next = ~after_delay;
  always @(edge_rhs) edge_seen = ~edge_rhs;
  always @(after_edge) edge_next = ~after_edge;
  initial begin
    delayed_rhs = #4 3'd5;
    after_delay = 3'd6;
  end
  initial begin
    edge_rhs = @(posedge gate) 3'd4;
    after_edge = 3'd3;
  end
  initial begin
    #1;
    if ({a,b,c,d} !== {3'd7,3'd0,3'd0,3'd0}) $fatal(1,"initial %d %d %d %d",a,b,c,d);
    if ({delay_seen, delay_next, edge_seen, edge_next} !== 12'o0000) $stop;
    if (decoded !== 10'h001) $stop;
    index = 10'h236;
    delayed = 1;
    declared = 1;
    two_state = 1;
    initialized = 1;
    #1;
    if ({a,b,c,d} !== {4{3'd6}}) $fatal(1,"after change %d %d %d %d",a,b,c,d);
    if (decoded !== 10'h001) $stop;
    index = 10'h2ff;
    gate = 1;
    #1;
    if (decoded !== 10'h114) $stop;
    if ({delay_seen, delay_next, edge_seen, edge_next} !== 12'o0034) $stop;
    #2;
    if ({delay_seen, delay_next, edge_seen, edge_next} !== 12'o2134) $stop;
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
