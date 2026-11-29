// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0
module lane(y, .a({a[3], a[2], a[1], a[0]}));
  input [0:3] a;
  output [3:0] y;
  assign y = a;
endmodule
module t;
  logic [3:0] a;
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
    end
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
