// DESCRIPTION: Verilator: Verilog Test module
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 Wilson Snyder
// SPDX-License-Identifier: CC0-1.0

module monitor(input bit clk, input bit [2:0] value, input bit enabled);
  function automatic int sample_value();
    return int'(value);
  endfunction

  covergroup automatic_cg @(posedge clk);
    option.per_instance = 1;
    cp: coverpoint sample_value() iff (enabled) {
      bins one = {1}; bins two = {2};
    }
  endgroup
  automatic_cg clocked = new();

  covergroup manual_cg(input bit [2:0] offset = '0);
    option.per_instance = 1;
    cp: coverpoint (value + offset) iff (enabled) {
      bins one = {1}; bins two = {2};
    }
  endgroup
  manual_cg original = new();
  manual_cg alias_handle;

  class holder;
    int value;
    function automatic int sample_value();
      return value;
    endfunction
    covergroup embedded;
      option.per_instance = 1;
      cp: coverpoint sample_value() {bins one = {1};}
    endgroup
    function new();
      embedded = new();
    endfunction
  endclass
  holder obj = new();
endmodule

module t;
  bit ca, cb, ea, eb;
  bit [2:0] va, vb;
  monitor ma(ca, va, ea), mb(cb, vb, eb);

  initial begin
    ma.alias_handle = ma.original;
    mb.alias_handle = mb.original;
    va = 1; vb = 2; ea = 1; eb = 0;
    #1;
    ma.alias_handle.sample();
    mb.alias_handle.sample();
    if (ma.original.get_inst_coverage() != 50 || mb.original.get_inst_coverage() != 0) $stop;

    eb = 1;
    #1;
    ca = 1;
    #1;
    if (ma.clocked.get_inst_coverage() != 50 || mb.clocked.get_inst_coverage() != 0) $stop;
    ca = 0; va = 2; vb = 1;
    #1;
    cb = 1;
    #1;
    if (ma.clocked.get_inst_coverage() != 50 || mb.clocked.get_inst_coverage() != 50) $stop;
    ma.alias_handle.sample();
    mb.alias_handle.sample();
    if (ma.original.get_inst_coverage() != 100 || mb.original.get_inst_coverage() != 50) $stop;

    // Both classes shadow the module's value and sampling function.
    ma.obj.value = 1; mb.obj.value = 0;
    ma.obj.embedded.sample();
    mb.obj.embedded.sample();
    if (ma.obj.embedded.get_inst_coverage() != 100 || mb.obj.embedded.get_inst_coverage() != 0) $stop;
    $write("*-* All Finished *-*\n");
    $finish;
  end
endmodule
