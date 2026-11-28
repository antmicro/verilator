// DESCRIPTION: Verilator: Array set expressions evaluated at covergroup construction
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

module t;
  typedef int queue_t[$];
  covergroup cg(input queue_t values) with function sample(int x);
    option.per_instance = 1;
    cp: coverpoint x { bins selected[] = values; }
  endgroup

  queue_t source;
  function automatic queue_t incremented(input queue_t values);
    queue_t result;
    foreach (values[i]) result.push_back(values[i] + 1);
    return result;
  endfunction
  covergroup by_call(input queue_t values) with function sample(int x);
    option.per_instance = 1;
    cp: coverpoint x { bins selected[] = incremented(values); }
  endgroup

  typedef int dynamic_t[];
  typedef int fixed_t[3];
  covergroup arrays(input dynamic_t dyn, input fixed_t fixed_vals) with function sample(int x);
    option.per_instance = 1;
    cp_dyn: coverpoint x { bins selected[] = dyn; }
    cp_fixed: coverpoint x { bins selected = fixed_vals; }
  endgroup

  arrays array_cov;
  dynamic_t dyn;
  fixed_t fixed_vals;
  cg first, second;
  by_call call_a, call_b;
  initial begin
    source = '{2, 5};
    first = new(source);
    call_a = new(source);
    source = '{6, 9, 12, 15};
    second = new(source);
    call_b = new(source);
    source = '{42};
    call_a.sample(43);
    call_b.sample(43);
    call_a.sample(2);
    call_b.sample(12);
    if (call_a.cp.get_inst_coverage() != 0 || call_b.cp.get_inst_coverage() != 0) $stop;
    call_a.sample(3);
    call_b.sample(13);
    if (call_a.cp.get_inst_coverage() != 50 || call_b.cp.get_inst_coverage() != 25) $stop;
    call_a.sample(6);
    call_b.sample(7);
    call_b.sample(10);
    call_b.sample(16);
    if (call_a.cp.get_inst_coverage() != 100 || call_b.cp.get_inst_coverage() != 100) $stop;
    first.sample(42);
    second.sample(42);
    first.sample(6);
    second.sample(2);
    if (first.cp.get_inst_coverage() != 0 || second.cp.get_inst_coverage() != 0) $stop;
    first.sample(2);
    second.sample(6);
    if (first.cp.get_inst_coverage() != 50 || second.cp.get_inst_coverage() != 25) $stop;
    first.sample(5);
    second.sample(12);
    if (first.cp.get_inst_coverage() != 100 || second.cp.get_inst_coverage() != 50) $stop;
    second.sample(9);
    second.sample(15);
    if (second.cp.get_inst_coverage() != 100) $stop;
    dyn = dynamic_t'({source, source, 99});
    fixed_vals = '{5, 9, 11};
    array_cov = new(dyn, fixed_vals);
    dyn.delete();
    fixed_vals = '{default:0};
    array_cov.sample(0);
    if (array_cov.cp_dyn.get_inst_coverage() != 0 || array_cov.cp_fixed.get_inst_coverage() != 0)
      $stop;
    array_cov.sample(42);
    if (array_cov.cp_dyn.get_inst_coverage() != 50) $stop;
    array_cov.sample(99);
    array_cov.sample(9);
    if (array_cov.cp_dyn.get_inst_coverage() != 100 || array_cov.cp_fixed.get_inst_coverage() != 100)
      $stop;
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
