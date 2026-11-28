// DESCRIPTION: Verilator: Value bins capture covergroup input arguments at construction
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

module t;
  class Parent;
    const int base;
    function new(int n);
      base = n;
    endfunction
  endclass
  class Embedded extends Parent;
    static const int bias = 2;
    const int step = 1;
    const int limit;
    covergroup cov(input int shift) with function sample(int v);
      cp: coverpoint v {
        bins bound = {limit};
        bins total = {base + limit + bias + step + shift};
      }
    endgroup
    function new(int n);
      super.new(n);
      limit = n + 1;
      cov = new(1);
    endfunction
  endclass
  class Config;
    int upper;
  endclass
  covergroup object_bins(input Config cfg) with function sample(int value);
    option.per_instance = 1;
    point: coverpoint value { bins maximum = {cfg.upper}; }
  endgroup
  covergroup cg(input int low, high) with function sample(int value, bit flag);
    option.per_instance = 1;
    point: coverpoint value {
      bins single = {high};
      bins span = {[low : high - 1]};
      bins values[] = {low, high + 1, low};
    }
    enabled: coverpoint flag;
    both: cross point, enabled;
  endgroup
  covergroup wide(input bit [39:0] high) with function sample(bit [39:0] value);
    option.per_instance = 1;
    point: coverpoint value { bins region = {[0 : high]}; }
  endgroup

  covergroup exclusions(input Config cfg) with function sample(int value);
    option.per_instance = 1;
    point: coverpoint value {
      bins allowed[] = {[1:4]};
      ignore_bins blocked = {cfg.upper};
      ignore_bins blocked_range = {[cfg.upper + 1 : cfg.upper + 1]};
    }
  endgroup

  initial begin
    automatic int bound = 6;
    automatic cg a = new(4, bound);
    automatic cg b;
    automatic Config cfg = new;
    automatic object_bins obj_a, obj_b;
    automatic exclusions exc_a, exc_b;
    automatic wide region = new(40'h02_0000_0000);
    automatic Embedded small_bounds = new(3), large_bounds = new(7);
    small_bounds.cov.sample(8);
    large_bounds.cov.sample(4);
    if (small_bounds.cov.cp.get_inst_coverage() != 0
        || large_bounds.cov.cp.get_inst_coverage() != 0) $stop;
    small_bounds.cov.sample(4);
    large_bounds.cov.sample(19);
    if (small_bounds.cov.cp.get_inst_coverage() != 50
        || large_bounds.cov.cp.get_inst_coverage() != 50) $stop;
    small_bounds.cov.sample(11);
    large_bounds.cov.sample(8);
    if (small_bounds.cov.cp.get_inst_coverage() != 100
        || large_bounds.cov.cp.get_inst_coverage() != 100) $stop;
    region.sample(40'h02_0000_0001);
    if (region.point.get_inst_coverage() != 0) $stop;
    region.sample(40'h01_0000_0001);
    if (region.point.get_inst_coverage() != 100) $stop;
    cfg.upper = 6;
    obj_a = new(cfg);
    cfg.upper = 11;
    obj_b = new(cfg);
    obj_a.sample(11);
    obj_b.sample(6);
    if (obj_a.point.get_inst_coverage() != 0 || obj_b.point.get_inst_coverage() != 0) $stop;
    obj_a.sample(6);
    obj_b.sample(11);
    if (obj_a.point.get_inst_coverage() != 100 || obj_b.point.get_inst_coverage() != 100) $stop;
    bound = 11;
    b = new(9, bound);
    a.sample(bound, 0);
    b.sample(6, 0);
    if (a.point.get_inst_coverage() != 0 || b.point.get_inst_coverage() != 0) $stop;
    a.sample(6, 0);
    b.sample(11, 1);
    if (a.point.get_inst_coverage() != 25 || b.point.get_inst_coverage() != 25) $stop;
    a.sample(4, 1);
    if (a.point.get_inst_coverage() != 75 || b.point.get_inst_coverage() != 25) $stop;
    b.sample(10, 0);
    if (b.point.get_inst_coverage() != 50) $stop;
    a.sample(7, 1);
    if (a.point.get_inst_coverage() != 100 || a.both.get_inst_coverage() != 50) $stop;
    cfg.upper = 2;
    exc_a = new(cfg);
    cfg.upper = 4;
    exc_b = new(cfg);
    cfg.upper = 1;
    exc_a.sample(2);
    exc_a.sample(3);
    exc_b.sample(4);
    if (exc_a.point.get_inst_coverage() != 0 || exc_b.point.get_inst_coverage() != 0) $stop;
    exc_a.sample(1);
    exc_a.sample(4);
    exc_b.sample(1);
    exc_b.sample(2);
    exc_b.sample(3);
    if (exc_a.point.get_inst_coverage() != 100 || exc_b.point.get_inst_coverage() != 100) $stop;
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
