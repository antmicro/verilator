// DESCRIPTION: Verilator: Verilog Test module
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 Antmicro
// SPDX-License-Identifier: CC0-1.0

module t;
  covergroup cg with function sample(bit [2:0] value);
    masked: coverpoint value {
      wildcard bins seq = (3'b?10 => 3'b??1 => 3'b?00);
    }
    ranged: coverpoint value {
      bins seq = ([1:3],6 => [4:5] => [0:1],7);
    }
  endgroup

  cg cov = new;
  initial begin
    cov.sample(6);
    cov.sample(0);
    cov.sample(4);
    if (cov.masked.get_inst_coverage() != 0 || cov.ranged.get_inst_coverage() != 0) $stop;
    cov.sample(6);
    cov.sample(7);
    cov.sample(4);
    if (cov.masked.get_inst_coverage() != 100 || cov.ranged.get_inst_coverage() != 0) $stop;
    cov.sample(2);
    cov.sample(5);
    cov.sample(7);
    if (cov.ranged.get_inst_coverage() != 100) $stop;
    $write("*-* All Finished *-*\n");
    $finish;
  end
endmodule
