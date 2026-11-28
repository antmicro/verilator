// DESCRIPTION: Verilator: Program instance completion and detached descendants
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

package counts;
  int started, ended, observed, value, child_started;
endpackage

program probe #(parameter int D = 2);
  initial begin
    ++counts::started;
    fork
      begin
        #1;
        ++counts::observed;
        #(D);
        $fatal(1, "Detached thread survived its program");
      end
    join_none
  end
  initial begin
    #(D);
    ++counts::ended;
  end
endprogram

program regions;
  initial begin
    fork
      counts::child_started = 1;
    join_none
    counts::value <= 7;
    #0;
    if (counts::value != 0 || counts::child_started != 1) $stop;
    wait (counts::value == 7);
  end
endprogram

module t;
  regions region_checks();
  probe #(2) early();
  probe #(5) late_inst();
  initial #10 $fatal(1, "All programs completed");
  final begin
    if ($time != 5 || counts::started != 2 || counts::ended != 2 || counts::observed != 2)
      $fatal(1, "Unexpected program lifetime");
    $display("*-* All Finished *-*");
  end
endmodule
