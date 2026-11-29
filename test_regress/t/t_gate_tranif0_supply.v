// DESCRIPTION: Active-low switches controlled by hierarchical supply nets
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0
module switch_pair(inout wire a, b, control_net);
  tranif0 gate(a,b,control_net);
endmodule
module bridge(inout wire a, b, control_net);
  switch_pair leaf(a,b,control_net);
endmodule
module contact(inout wire a);
  wire b;
  tran pad(a,b);
`ifdef SHORTED
  assign (supply1,supply0) b = 1;
`endif
endmodule
module t;
  tri a,b,c,d;
  bit drive_a, drive_b;
`ifdef OPEN
  supply1 rail;
`else
  supply0 rail;
`endif
`ifdef CONTACTS
  supply1 high_supply;
  contact ground_contact(rail), power_contact(high_supply);
`endif
`ifdef SHORTED
  contact joined(rail);
`endif
  assign a = drive_a ? 1'b1 : 1'bz;
  assign b = drive_b ? 1'b0 : 1'bz;
  bridge pair0(a,b,rail);
`ifdef MIXED
  supply1 other;
  bridge pair1(c,d,other);
`elsif MISSING
  bridge pair1(c,d,);
`else
  bridge pair1(c,d,rail);
`endif
`ifdef FORCED
  initial begin #1; force rail = 1; #1; release rail; end
`endif
`ifdef CONTENDED
  assign (supply0,supply1) rail = 1'b1;
`endif
  initial begin
    #1;
    if (a !== 1'bz || b !== 1'bz) $fatal(1,"idle");
    drive_a=1;
    #1;
`ifdef OPEN
    if (b !== 1'bz) $fatal(1,"open switch");
`else
    if (b !== 1) $fatal(1,"closed switch");
`endif
    drive_a=0; drive_b=1;
    #1;
`ifdef OPEN
    if (a !== 1'bz) $fatal(1,"reverse disconnected");
`else
    if (a !== 0) $fatal(1,"reverse connected");
`endif
    drive_b=0;
    #1;
    if (a !== 1'bz || b !== 1'bz || c !== 1'bz || d !== 1'bz) $fatal(1,"release");
    $display("*-* All Finished *-*"); $finish;
  end
endmodule
