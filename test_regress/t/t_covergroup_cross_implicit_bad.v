// DESCRIPTION: Verilator: Verilog Test module
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 Antmicro
// SPDX-License-Identifier: CC0-1.0

module t;
  real voltage;
  bit enabled;
  covergroup cg;
    sample_cross: cross voltage, enabled;
  endgroup
  cg sample_cov = new;
endmodule
