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
  constraint peers { identity(a) == identity(b); identity(identity(a)) == 1; }
endclass

class Defaults;
  rand bit a, b;
  function bit identity(bit x);
    return x;
  endfunction
  constraint defaults { a == 1; soft b == identity(a); }
endclass

module t;
  function automatic bit identity(bit x);
    return x;
  endfunction

  initial begin
    automatic Ordered ordered = new;
    automatic Directional directional = new;
    automatic Peers peers = new;
    automatic Defaults defaults = new;
    bit scope_arg, scope_result, saw_zero;
    int successes, failures, scope_success, scope_failure;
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
