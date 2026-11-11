// DESCRIPTION: Verilator: SystemVerilog regression test
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

package counts;
  int starts[16];
  int nested_starts[16];
endpackage

interface child #(parameter int W = 1);
  initial counts::nested_starts[W]++;
endinterface

interface sample_if #(bit [3:0] N = 5, int LAST = int'(N) - 1,
                      type UNIT_T = bit [LAST:0], type DATA_T = bit [$bits(UNIT_T)-1:0]);
  DATA_T data;
  child #($bits(data)) u_child();
  initial counts::starts[$bits(data)]++;
endinterface

class holder #(type IF_T = virtual sample_if);
  IF_T vif;
  function int width(); return $bits(vif.data); endfunction
  function int value(); return int'(vif.data); endfunction
endclass

class agent #(int N = 5, type DATA_T = bit [N-1:0],
              type IF_T = virtual sample_if #(.DATA_T(DATA_T), .N(N)))
  extends holder #(IF_T);
endclass

module t;
  sample_if #(4'(25)) pins();
  sample_if #(.N(9), .DATA_T(bit [4:0])) override_pins();
  sample_if default_pins();

  initial begin
    automatic agent #(9) assigned_handle = new;
    automatic agent #(4) unassigned_handle = new;
    automatic agent #(5, bit [4:0]) explicit_default = new;
    automatic agent #(9, bit [4:0]) overridden = new;
    pins.data = 9'h100;
    assigned_handle.vif = pins;
    default_pins.data = 5'h1a;
    explicit_default.vif = default_pins;
    override_pins.data = 5'h1f;
    overridden.vif = override_pins;
    if (overridden.width() != 5 || overridden.value() != 31) $fatal;
    #1;
    if (counts::starts[4] != 0 || counts::nested_starts[4] != 0) $fatal;
    if (counts::starts[5] != 2 || counts::nested_starts[5] != 2) $fatal;
    if (counts::starts[9] != 1 || counts::nested_starts[9] != 1) $fatal;
    if (assigned_handle.width() != 9 || assigned_handle.value() != 256) $fatal;
    if (unassigned_handle.width() != 4) $fatal;
    if (explicit_default.width() != 5 || explicit_default.value() != 26) $fatal;
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
