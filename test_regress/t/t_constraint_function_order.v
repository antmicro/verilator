// DESCRIPTION: Verilator: Function argument priority in random constraints (IEEE 1800-2023 18.5.11)
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

class Ordered;
  rand bit a, b, c;
  bit reverse_enabled;
  function bit identity(bit x);
    bit copy = x;
    return copy;
  endfunction
  constraint forward_c { b == identity(a); c == identity(b); }
  constraint source_c { a == 1; }
  constraint reverse_c { if (reverse_enabled) a == identity(c); }
endclass

class Directional;
  rand bit arg, result;
  function bit identity(bit x);
    return x;
  endfunction
  constraint c { result == identity(arg); result == 1; }
endclass

class Peers;
  rand bit a, b;
  function bit identity(bit x);
    return x;
  endfunction
  constraint roots { a == 1; b == 1; }
  rand bit bvand;
  constraint operator_name { bvand == identity(a & b); }
  constraint peers { identity(a) == identity(b); identity(identity(a)) == 1; identity(identity(a)) == identity(a); }
endclass

class Defaults;
  rand bit a, b;
  function bit identity(bit x);
    return x;
  endfunction
  constraint defaults { a == 1; soft b == identity(a); }
endclass

class Field;
  rand int value;
endclass

class SoftNames;
  rand Field left, right;
  rand int a, aa, before_a;
  rand bit prefer, enabled, guarded;
  rand int data[], database[];
  constraint defaults {
    data.size() inside {[1:4]};
    database.size() == 1;
    soft aa == 11;
    soft before_a == 13;
    soft a == 7;
    enabled == 1;
    soft guarded == 0;
    if (enabled) { soft guarded == 1; }
    soft prefer == 0;
    soft right.value == 17;
    soft database[0] == 19;
    soft (left.value == 5 && prefer == 1);
    soft (data.size() == 2 && prefer == 1);
  }
  function new(); left = new; right = new; endfunction
endclass

class ConditionalRead;
  rand bit a, b;
  bit reverse;
  function automatic bit id(bit x); return x; endfunction
  constraint c { a == 1; b == id(a); a == (reverse ? id(b) : 1'b1); }
endclass

class Callee;
  rand bit statevar;
  function automatic bit f(bit x); return statevar ^ x; endfunction
endclass
class StateRead;
  rand bit a, b;
  Callee obj;
  function new(); obj = new; endfunction
  constraint c { a == 1; b == obj.f(a); }
endclass

class Data;
  rand bit x;
endclass
class NestedReads;
  rand bit a, b, z;
  rand Data slots[2];
  bit index;
  function new(); foreach (slots[i]) slots[i] = new; endfunction
  function automatic bit id(bit x); return x; endfunction
  function automatic bit choose(bit first, bit unused); return first; endfunction
  constraint value { a == 1; b == 1; slots[0].x == 0; slots[1].x == 1; }
  constraint forward { z == choose(id(a), b); }
  constraint indexed { z == id(slots[index].x); }
  constraint backwards { soft slots[index].x == id(z); }
endclass
class UniqueRead;
  rand bit data[2], empty[], result;
  function automatic bit id(bit x); return x; endfunction
  constraint c { empty.size() == 0; unique {data, empty}; result == id(data[0]); }
endclass
class Explicit;
  rand bit x, y;
  constraint c { solve x before y; x == y; y == 1; }
endclass

class StructRead;
  typedef struct {bit x; bit other;} pair_t;
  rand pair_t entries[int];
  rand bit result;
  int key;
  function automatic bit id(bit x); return x; endfunction
  constraint c { result == id(entries[key].x); result == 1; }
  function void check();
    int success, failure;
    entries[3] = '{default:0};
    key = 3;
    repeat (64) begin
      if (bit'(randomize())) begin
        if (!entries[3].x || !result) $stop;
        ++success;
      end else ++failure;
    end
    if (success == 0 || failure == 0) $stop;
  endfunction
endclass

module t;
  function automatic bit identity(bit x);
    return x;
  endfunction

  task automatic check_reads;
    StructRead fields = new;
    ConditionalRead cond = new;
    StateRead states = new;
    NestedReads reads = new;
    Explicit explicit_order = new;
    UniqueRead unique_read = new;
    fields.check();
    if (!bit'(cond.randomize()) || !cond.b) $stop;
    cond.b.rand_mode(0);
    cond.reverse = 1;
    if (!bit'(cond.randomize()) || !cond.a || !cond.b) $stop;
    cond.b.rand_mode(1);
    cond.reverse = 0;
    if (!bit'(cond.randomize())) $stop;
    for (int i = 0; i < 4; ++i) begin
      states.obj.statevar = 1'(i);
      if (!bit'(states.randomize()) || states.b != (states.a ^ states.obj.statevar)) $stop;
    end
    reads.index = 1;
    reads.backwards.constraint_mode(0);
    if (!bit'(reads.randomize()) || !reads.z) $stop;
    reads.backwards.constraint_mode(1);
    if (!bit'(reads.randomize() with {disable soft z;}) || !reads.z) $stop;
    reads.slots[1].x.rand_mode(0);
    if (!bit'(reads.randomize()) || !reads.z) $stop;
    reads.slots[1].x.rand_mode(1);
    reads.backwards.constraint_mode(0);
    reads.forward.constraint_mode(0);
    reads.index = 0;
    if (!bit'(reads.randomize()) || reads.z) $stop;
    repeat (64) begin
      if (!bit'(unique_read.randomize()) || unique_read.data[0] == unique_read.data[1]
          || unique_read.result != unique_read.data[0]) $stop;
      if (!bit'(explicit_order.randomize()) || !explicit_order.x || !explicit_order.y) $stop;
    end
  endtask

  initial begin
    automatic Ordered ordered = new;
    automatic Directional directional = new;
    automatic Peers peers = new;
    automatic Defaults defaults = new;
    bit scope_arg, scope_result, saw_zero;
    int successes, failures, scope_success, scope_failure;
    automatic SoftNames names = new;
    check_reads();
    if (!bit'(names.randomize() with { disable soft a; disable soft left.value;
                                      disable soft data; disable soft enabled; a == 23; })) $stop;
    if (names.a != 23 || names.aa != 11 || names.before_a != 13 || names.prefer || !names.guarded
        || names.right.value != 17 || names.database[0] != 19) $stop;
    if (ordered.randomize() != 1 || {ordered.a, ordered.b, ordered.c} != 3'b111) $stop;
    if (peers.randomize() != 1 || !peers.bvand) $stop;
    ordered.reverse_enabled = 1;
    ordered.reverse_c.constraint_mode(0);
    if (ordered.randomize() != 1) $stop;
    ordered.reverse_c.constraint_mode(1);
    ordered.c.rand_mode(0);
    if (ordered.randomize() != 1) $stop;

    // The restriction result == 1 must not influence the earlier draw of arg.
    repeat (64) begin
      if (defaults.randomize() with {disable soft a;} != 1 || !defaults.a) $stop;
      if (!defaults.b) saw_zero = 1;
      if (directional.randomize() == 1) begin
        if (!directional.arg || !directional.result) $stop;
        ++successes;
      end else begin
        ++failures;
      end
      if (std::randomize(scope_arg, scope_result) with {
            scope_result == identity(scope_arg); scope_result == 1;
          } == 1) begin
        if (!scope_arg || !scope_result) $stop;
        ++scope_success;
      end else begin
        ++scope_failure;
      end
    end
    if (!saw_zero) $stop;
    if (scope_success == 0 || scope_failure == 0) $stop;
    if (successes == 0 || failures == 0) $stop;
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
