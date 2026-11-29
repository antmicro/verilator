// DESCRIPTION: Only elaborated modules may contribute global bind directives
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

package observed;
  int hits[6];
endpackage

module probe #(parameter int Kind = 0);
  initial ++observed::hits[Kind];
endmodule

module leaf;
endmodule

module unused_source;
  bind leaf probe unused_all();
  bind t.dut probe #(1) unused_instance();
endmodule

interface unused_iface;
  bind leaf probe unused_iface_all();
endinterface

interface selected_iface;
  bind leaf probe #(4) selected_iface_all();
endinterface

module selected_source;
  bind leaf probe #(2) selected_all();
  bind t.dut probe #(3) selected_instance();
endmodule

module t;
  leaf dut();
  leaf other();
  selected_iface selected_if();
  if (0) begin : unused_path
    unused_iface iface();
  end
  initial begin
    #1;
    if (observed::hits != '{0, 0, 2, 1, 2, 2}) $fatal(1, "counts %p", observed::hits);
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule

bind t selected_source selected();
bind leaf probe #(5) from_unit();
