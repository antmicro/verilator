// DESCRIPTION: Only elaborated generate branches install an instance bind
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

package observed;
  int counts[2];
endpackage

module probe #(parameter int Id = 0);
  initial observed::counts[Id]++;
endmodule

module leaf #(parameter int Id = 0);
endmodule

module container #(parameter int Id = 0);
  for (genvar i = 0; i < 2; ++i) begin : g
    leaf #(Id) u();
  end
endmodule

module fixture #(parameter int Id = 0, parameter bit Enabled = 0);
  container #(Id) dut();
  if (Enabled) begin : check_it
    bind dut.g[1].u probe #(Id) from_if();
  end
  case (Enabled)
    1: begin : chosen
      bind dut.g[1].u probe #(Id) from_case();
    end
    default: begin : skipped
      if (Enabled) bind dut.g[3].u probe invalid();
    end
  endcase
  for (genvar i = 0; i < int'(Enabled); ++i) begin : once
    bind dut.g[0].u probe #(Id) from_loop();
  end
endmodule

module t;
  fixture #(0, 0) disabled();
  fixture #(1, 1) enabled();
  initial begin
    #1;
    if (observed::counts[0] != 0 || observed::counts[1] != 3) $fatal;
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
