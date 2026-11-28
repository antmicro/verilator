// DESCRIPTION: Verilator: Verilog Test module
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 Wilson Snyder
// SPDX-License-Identifier: CC0-1.0

package ScalarRules;
  typedef class Bundle;
  virtual class Rule;
    Bundle link;
  endclass
  class MaskRule extends Rule;
    int pre_count, post_count;
    function void pre_randomize(); pre_count++; endfunction
    function void post_randomize(); post_count++; endfunction
    rand bit [3:0] local_value;
    constraint c {
      local_value[3:2] == 1;
      link.value == local_value;
    }
  endclass
  class ParityRule extends Rule;
    constraint c { link.value[0] == 1; }
  endclass
  class Bundle;
    rand bit [3:0] value;
    rand Rule rules[$];
    constraint c { value[1] == 0; }
  endclass
  function automatic void check();
    Bundle active = new;
    Bundle outside = new;
    MaskRule m = new;
    MaskRule other = new;
    ParityRule p = new;
    m.link = active;
    other.link = outside;
    p.link = active;
    outside.value = 6;
    active.value = 15;
    active.rules = {m, other, p, m, null};
    repeat (3) begin
      if (active.randomize() == 0) $fatal(1, "joint solve");
      if (outside.value != 6 || other.local_value != 6) $fatal(1, "fixed object changed");
      if (active.value != 5 || m.local_value != 5) $fatal(1, "aliased value mismatch");
    end
    if (m.pre_count != 3 || m.post_count != 3 || other.pre_count != 3 || other.post_count != 3)
      $fatal(1, "callback count %d %d", m.pre_count, m.post_count);
    active.rules.delete();
    active.rules.push_back(m);
    m.local_value = 5;
    m.local_value.rand_mode(0);
    if (active.randomize() != 1 || active.value != 5 || m.local_value != 5) $stop;
    m.local_value.rand_mode(1);
    active.rules.rand_mode(0);
    if (active.randomize() with {value == 9;} != 1 || m.local_value != 5) $stop;
    active.rules.rand_mode(1);
    active.rules.delete();
    active.rules.push_back(p);
    if (active.randomize() with { value == 9; } != 1) $fatal(1, "inline");
    if (active.value != 9 || m.local_value != 5 || other.local_value != 6) $fatal(1, "stale handle");
    active.rules.delete();
    if (active.randomize() with { value == 0; } != 1) $fatal(1, "empty");
    if (active.value != 0) $fatal(1, "stale restriction");
  endfunction
endpackage

package ArrayRules;
  typedef class Bundle;
  virtual class Rule;
    Bundle owner;
  endclass
  class Equal extends Rule;
    rand bit [3:0] mirror[$:2];
    constraint relation {
      mirror.size() == owner.values.size();
      foreach (mirror[k]) mirror[k] == owner.values[k];
      foreach (mirror[k]) mirror[k] inside {[1:3]};
    }
  endclass
  class Bundle;
    rand Rule rules[$];
    rand bit [3:0] values[$];
    constraint shape { soft values.size() == 2; }
  endclass
  function automatic void check();
    Bundle b = new;
    Equal e = new;
    e.owner = b; b.rules.push_back(e);
    if (b.randomize() with { foreach (values[i]) values[i] == 4; } != 0) $fatal(1,"expected failure");
    if (b.values.size() != 0 || e.mirror.size() != 0) $fatal(1,"failed solve changed shape %d %d", b.values.size(),e.mirror.size());
    if (b.randomize() with {values.size() == 4;} != 0) $fatal(1, "queue upper bound");
    if (b.randomize() != 1) $fatal(1, "randomize");
    if (e.mirror.size() != 2 || e.mirror != b.values) $fatal(1, "shape");
    foreach (b.values[i]) if (!(b.values[i] inside {[1:3]})) $fatal(1,"element");
    if (b.randomize() with {values[1] == 2;} != 1 || b.values[1] != 2
        || e.mirror != b.values) $fatal(1,"inline element");
  endfunction
endpackage

module t;
  initial begin
    ScalarRules::check();
    ArrayRules::check();
    $write("*-* All Finished *-*\n");
    $finish;
  end
endmodule
