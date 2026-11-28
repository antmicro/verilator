// DESCRIPTION: Verilator: Shared rand child identity in a global constraint solve
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 OpenAI
// SPDX-License-Identifier: CC0-1.0

class device_cfg;
  rand int unsigned count;
  int pre_calls, post_calls;
  function void pre_randomize(); pre_calls++; endfunction
  function void post_randomize(); post_calls++; endfunction
  rand byte unsigned ids[$];
  constraint sizes { ids.size() == count; }
  constraint values { foreach (ids[i]) ids[i] == 8'(count + i); }
endclass
class trace_cfg;
  rand device_cfg device;
endclass
class env_cfg;
  rand device_cfg device;
  rand trace_cfg trace;
  int unsigned nested_count;
  constraint pins {
    device.count == 2;
    trace.device.count == nested_count;
  }
endclass
typedef bit [6:0] data_queue_t[$];

class QueueLeaf;
  rand data_queue_t data;
  constraint extent { data.size() == 1; }
endclass

class QueueBranch;
  rand QueueLeaf leaf;
endclass

class QueueOwner;
  rand QueueLeaf first;
  rand QueueBranch second;

  function int attempt(bit [6:0] a, b);
    return randomize() with {
      foreach (first.data[i]) first.data[i] == local::a;
      foreach (second.leaf.data[i]) second.leaf.data[i] == local::b;
    };
  endfunction
endclass

module t;
  function automatic bit valid(device_cfg d, int n);
    if (d.count != n || d.ids.size() != n) return 0;
    foreach(d.ids[i]) if (d.ids[i] != 8'(n + i)) return 0;
    return 1;
  endfunction
  initial begin
    env_cfg e;
    device_cfg old;
    int ok;
    e = new;
    e.trace = new;
    e.device = new;
    e.trace.device = new;
    e.nested_count = 4;
    ok = e.randomize();
    if (ok != 1 || !valid(e.device, 2) || !valid(e.trace.device, 4)) $fatal(1, "initial distinct queues");
    if (e.device.pre_calls != 1 || e.trace.device.post_calls != 1) $stop;
    old = e.trace.device;
    e.trace.device = e.device;
    e.nested_count = 2;
    ok = e.randomize();
    if (ok != 1 || !valid(e.device, 2) || !valid(old, 4)) $fatal(1, "shared queues");
    if (e.device.pre_calls != 2 || e.device.post_calls != 2 || old.pre_calls != 1) $stop;
    e.nested_count = 5;
    ok = e.randomize();
    if (ok != 0 || !valid(e.device, 2) || !valid(old, 4)) $fatal(1, "conflicting shared queues");
    if (e.device.pre_calls != 3 || e.device.post_calls != 2 || old.post_calls != 1) $stop;
    e.trace.device = new;
    ok = e.randomize();
    if (ok != 1 || !valid(e.device, 2) || !valid(e.trace.device, 5) || !valid(old, 4))
      $fatal(1, "rebound distinct queues");
    if (e.device.pre_calls != 4 || e.device.post_calls != 3 || e.trace.device.pre_calls != 1) $stop;
    e.trace.device = e.device;
    e.nested_count = 2;
    if (e.randomize() with {trace.device.count == 3;} != 0) $stop;
    if (e.device.pre_calls != 5 || e.device.post_calls != 3 || !valid(e.device, 2)) $stop;
    if (e.randomize() with {trace.device.count == 2;} != 1) $stop;
    if (e.device.pre_calls != 6 || e.device.post_calls != 4 || !valid(e.device, 2)) $stop;
    begin
      automatic QueueOwner owner = new;
      owner.first = new;
      owner.second = new;
      owner.second.leaf = owner.first;
      owner.first.data = '{83};
      if (owner.attempt(2, 5) != 0 || owner.first.data != data_queue_t'{83}) $stop;
      // An empty queue can satisfy both foreach loops until the size solve grows it.
      owner.first.data.delete();
      if (owner.attempt(2, 5) != 0 || owner.first.data.size() != 0) $stop;
      if (owner.attempt(41, 41) != 1 || owner.first.data != data_queue_t'{41}) $stop;
      owner.second.leaf = new;
      if (owner.attempt(2, 5) != 1 || owner.first.data != data_queue_t'{2} ||
          owner.second.leaf.data != data_queue_t'{5}) $stop;
    end
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
