// DESCRIPTION: Verilator: SystemVerilog test module
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

module monitor(input bit clk, output int failures);
  always @(posedge clk) begin
    inferred: assert property (0) else ++failures;
  end
endmodule

module t;
  bit clk, cancel_at_maturity;
  int n, target_failures, sibling_failures, edge_reports;
  int values[$];
  monitor target(clk, target_failures), sibling(clk, sibling_failures);

  function void record(int value);
    values.push_back(value);
  endfunction
  function void record_edge();
    ++edge_reports;
  endfunction

  always @(posedge clk) begin : checks
    observed_edge: assert #0 (0) else record_edge();
    observed_scope: assert #0 (0) else $display("OBSERVED %m %0t", $time);
    final_edge: assert final (0) else $display("FINAL EDGE %m %0t", $time);
  end
  // An Observed report is already mature when the Reactive action kills both.
  controller: assert property (@(posedge clk) cancel_at_maturity) begin
    $assertkill(0, checks.observed_edge, checks.observed_scope, checks.final_edge);
    $asserton(0, checks.observed_edge, checks.observed_scope, checks.final_edge);
  end else begin end

  initial begin
    for (n = 0; n < 4; ++n) begin
      observed: assert #0 (0) else record(n);
      final_report: assert final (0) else $display("FINAL VALUE %0d", n);
      if (n == 1) begin
        $assertkill(0, observed, final_report);
        $asserton(0, observed, final_report);
      end
    end
    #1;
    if (values.size() != 2 || values[0] != 2 || values[1] != 3) $stop;
    $assertkill(0, t.target);
    cancel_at_maturity = 1;
    #1 clk = 1;
    #1 clk = 0;
    if (target_failures != 0 || sibling_failures != 1 || edge_reports != 1) $stop;
    $asserton(0, t.target);
    cancel_at_maturity = 0;
    #1 clk = 1;
    #1 clk = 0;
    if (target_failures != 1 || sibling_failures != 2 || edge_reports != 2) $stop;
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
