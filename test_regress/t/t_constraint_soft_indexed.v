// DESCRIPTION: Verilator: Dependencies of soft constraints (IEEE 1800-2023 18.5.13.2)
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

class Leaf;
  rand int value;
endclass

class Slot;
  rand Leaf field_v;
  function new();
    field_v = new;
  endfunction
endclass

class Indexed;
  rand Slot slots[2];
  rand bit enabled, fallback, guarded;
  bit index_v;
  constraint defaults {
    enabled == 1;
    soft fallback == 0;
    soft guarded == 0;
    if (enabled) soft (slots[index_v].field_v.value == 83 && fallback);
    if (slots[index_v].field_v.value == 83) soft guarded;
  }
  function new();
    foreach (slots[i]) slots[i] = new;
  endfunction
endclass

class Empty;
  rand bit enabled, fallback;
  constraint defaults {
    enabled == fallback;
    soft fallback;
    if (enabled) soft 1'b0;
  }
endclass

class State;
  bit state_v;
  rand bit wanted, guarded, state_only;
  constraint defaults {
    soft wanted == 0;
    soft guarded == 0;
    soft (!state_v || wanted);
    if (state_v) soft guarded;
    soft state_only;
    if (state_only) soft !state_v;
  }
endclass

class BaseState;
  rand bit x, base_mark;
  constraint defaults { soft !base_mark; soft (x && base_mark); }
endclass

class ChildState extends BaseState;
  bit x;
  rand bit child_mark;
  constraint child_c { soft !child_mark; soft (x && child_mark); }
endclass

class Sizes;
  rand int values[];
  rand bit fallback;
  constraint defaults {
    values.size() inside {[1:4]};
    soft fallback == 0;
    soft (values.size() == 2 && fallback);
    soft values[0] == 17;
  }
endclass

class LinkedDefaults;
  rand byte unsigned value, shadow_value;
  rand LinkedDefaults links[];
  bit enabled, prefer_pair;
  constraint defaults {
    if (enabled) {
      soft shadow_value == 21;
      soft links[0].value == shadow_value;
      if (prefer_pair) soft (links[0].value == 13 && shadow_value == 13);
    }
  }
  rand bit select_rule;
  bit guarded;
  constraint guarded_defaults {
    if (guarded && select_rule) {
      soft shadow_value == 21;
      foreach (links[i]) {
        if (links[i] != null) soft links[i].value == shadow_value;
        else soft shadow_value == 27;
      }
    }
  }
  function new();
    links = new[1];
    links[0] = this;
  endfunction
endclass

module t;
  initial begin
    automatic Indexed p = new;
    automatic Empty e = new;
    automatic Sizes s = new;
    automatic State st = new;
    automatic ChildState child = new;
    automatic LinkedDefaults root = new;
    automatic LinkedDefaults peer = new;
    root.enabled = 1;
    if (root.randomize() with {value == 9;} != 1 || root.shadow_value != 9) $stop;
    if (root.randomize() with {disable soft value; value == 9;} != 1
        || root.value != 9 || root.shadow_value != 21) $stop;
    root.prefer_pair = 1;
    if (root.randomize() != 1 || root.shadow_value != 13) $stop;
    if (root.randomize() with {disable soft value;} != 1 || root.shadow_value != 21) $stop;
    if (root.randomize() with {
      disable soft value;
      soft shadow_value == 3;
      disable soft shadow_value;
      soft shadow_value == 5;
    } != 1 || root.shadow_value != 5) $stop;
    root.prefer_pair = 0;
    root.links[0] = peer;
    if (root.randomize() with {disable soft value; value == 9; links[0].value == 33;} != 1
        || root.value != 9 || peer.value != 33 || root.shadow_value != 33) $stop;
    root.enabled = 0;
    root.guarded = 1;
    root.links[0] = root;
    if (root.randomize() with {select_rule == 1; value == 9;} != 1
        || root.shadow_value != 9) $stop;
    if (root.randomize() with {select_rule == 1; value == 9; disable soft value;} != 1
        || root.shadow_value != 21) $stop;
    root.links[0] = null;
    if (root.randomize() with {select_rule == 1;} != 1 || root.shadow_value != 27) $stop;
    if (root.randomize() with {select_rule == 0; shadow_value == 31;} != 1
        || root.shadow_value != 31) $stop;
    for (int i = 0; i < 2; ++i) begin
      p.index_v = 1'(i);
      if (i == 1) begin
        p.slots[i].field_v.value = 83;
        p.slots[i].field_v.value.rand_mode(0);
      end
      if (!bit'(p.randomize() with { disable soft enabled; })) $stop;
      if (p.slots[i].field_v.value != 83 || !p.fallback || !p.guarded) $stop;
      if (!bit'(p.randomize() with {
          slots[index_v].field_v.value == 83;
          disable soft slots[index_v].field_v.value;
      })) $stop;
      if (p.fallback || !p.guarded) $stop;
    end
    if (!bit'(e.randomize() with { disable soft enabled; })) $stop;
    if (e.enabled || e.fallback) $stop;
    child.x = 1;
    if (!bit'(child.randomize() with { disable soft x; })) $stop;
    if (!child.base_mark || child.child_mark) $stop;
    st.state_v = 1;
    if (!bit'(st.randomize())) $stop;
    if (!st.wanted || !st.guarded || st.state_only) $stop;
    if (!bit'(st.randomize() with { disable soft state_v; })) $stop;
    if (st.wanted || !st.guarded || !st.state_only) $stop;
    if (!bit'(s.randomize() with { disable soft values.size(); })) $stop;
    if (s.fallback || s.values[0] != 17) $stop;
    if (!bit'(s.randomize() with { disable soft values.size; })) $stop;
    if (s.fallback || s.values[0] != 17) $stop;
    $write("*-* All Finished *-*\n");
    $finish;
  end
endmodule
