// DESCRIPTION: Select global binds from the generate containing their directives
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

package observed;
  int local_hits;
  int external_hits;
  int bad_hits;
endpackage

module probe #(parameter int Kind = 0);
  initial case (Kind)
    0: ++observed::bad_hits;
    1: ++observed::local_hits;
    2: ++observed::external_hits;
  endcase
endmodule

module leaf;
endmodule
module host;
  for (genvar i = 0; i < 2; ++i) begin : g
    leaf u();
  end
endmodule

module config_source #(parameter bit Enabled = 0);
  if (Enabled) begin : selected
    bind leaf probe #(1) on_each();
    bind t.dut.g[1].u probe #(2) on_one();
  end
  if (Enabled && !Enabled) begin : inactive
    bind leaf probe inactive_all();
    bind t.dut.g[0].u probe inactive_one();
    bind t.dut.g[3].u probe inactive_missing();
    bind t.dut.missing probe inactive_unknown();
  end
endmodule

module off_source #(parameter bit Enabled = 1);
  if (Enabled) begin : selected
    bind leaf probe default_all();
    bind t.dut.g[0].u probe default_one();
  end
endmodule

module t;
  host dut();
  off_source #(0) off_only();
  config_source #(0) off();
  config_source #(1) on();
  initial begin
    #1;
    if (observed::local_hits != 2 || observed::external_hits != 1 || observed::bad_hits != 0)
      $fatal(1, "module-type=%0d external=%0d inactive=%0d",
             observed::local_hits, observed::external_hits, observed::bad_hits);
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
