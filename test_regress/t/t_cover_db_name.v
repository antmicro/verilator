// DESCRIPTION: Verilator: Verilog Test module
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 Antmicro
// SPDX-License-Identifier: CC0-1.0

module t;
  string filename;
  initial begin
    if (!$value$plusargs("db=%s", filename)) $stop;
    $set_coverage_db_name("unused-coverage.dat");
    $set_coverage_db_name(filename);
    sample_hit: cover (1);
    $write("*-* All Finished *-*\n");
    $finish;
  end
endmodule
