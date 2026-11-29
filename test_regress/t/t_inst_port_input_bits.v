// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0
module lane(y, .a({a[3], a[2], a[1], a[0]}));
  input [0:3] a;
  output [3:0] y;
  assign y = a;
endmodule
module lanes(.pad({hi[1], lo[3]}), .aux({lo[2], hi[0]}), snapshot);
  input [1:0] hi;
  input [3:2] lo;
  output [3:0] snapshot;
  wire [1:0] pad = hi ^ lo;
  assign snapshot = {hi, lo};
endmodule
module packed_lanes #(parameter int W = 1)(.d({a[0], a[1]}), y);
  input wire [1:0][W-1:0] a;
  output wire [2*W-1:0] y;
  assign y = a;
endmodule
module selected_lanes #(parameter int W = 2)
  (.data({upper[W-1:0], lower[0+:W]}), .direct(whole), .edge_bit(matrix[1][W-1]), y);
  input [W-1:0] upper, lower, whole;
  input [1:0][W-1:0] matrix;
  output [3*W:0] y;
  assign y = {whole, lower, upper, matrix[1][W-1]};
endmodule
module t;
  logic [3:0] a;
  wire [1:0] pad = a[3:2], aux = a[1:0];
  wire [3:0] snapshot, aliases_named, aliases_pos, aliases_short;
  lanes named(.aux(aux), .snapshot(aliases_named), .pad(pad));
  lanes positional(pad, aux, aliases_pos);
  lanes shorthand(.pad, .aux, .snapshot(aliases_short));
  lanes wstar(.*);

  wire [1:0] pair_y;
  wire [7:0] octet_y;
  packed_lanes #(1) bits(a[1:0], pair_y);
  packed_lanes #(4) nibbles({a, ~a}, octet_y);

  wire [6:0] selected2;
  wire [12:0] selected4;
  selected_lanes #(2) split2(.data(a), .direct(~a[1:0]), .edge_bit(a[0]), .y(selected2));
  selected_lanes #(4) split4({~a, a}, a, a[3], selected4);

  wire [3:0] named_y, positional_y, y;
  lane n(.y(named_y), .a(a));
  lane p(positional_y, a);
  lane via_star(.*);
  initial begin
    for (int i = 0; i < 16; ++i) begin
      a = 4'(i);
      #1;
      if (named_y !== {a[0],a[1],a[2],a[3]} || named_y !== positional_y || named_y !== y)
        $fatal(1,"port order: input %b named %b positional %b", a, named_y, positional_y);
      if (selected2 !== {~a[1:0], a[1:0], a[3:2], a[0]}) $stop;
      if (selected4 !== {a, a, ~a, a[3]}) $stop;
      if (pair_y !== {a[0], a[1]} || bits.a !== pair_y) $stop;
      if (octet_y !== {~a, a} || nibbles.a !== octet_y) $stop;
      if (n.a !== named_y) $stop;
      if (snapshot !== {pad[1], aux[0], pad[0], aux[1]}) $stop;
      if ({aliases_named, aliases_pos, aliases_short} !== {3{snapshot}}) $stop;
      if (named.hi !== snapshot[3:2] || named.lo !== snapshot[1:0]) $stop;
      if (named.pad !== (named.hi ^ named.lo)) $stop;
    end
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule

`ifdef TEST_TOP_PORT
module exported(.external({lo, hi}), mirror);
  input [1:0] lo, hi;
  output wire [3:0] mirror;
  wire [3:0] external = {hi, lo};
  assign mirror = external;
  import "DPI-C" context function void vpi_deposit(input string path, input int value);
  initial begin
    for (int i = 0; i < 16; ++i) begin
      vpi_deposit("TOP.external", i);
      #1;
      if (mirror !== {i[1:0], i[3:2]}) $stop;
    end
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
`endif
