// DESCRIPTION: Verilator: Skip inactive object references in constraint implications
//
// This file ONLY is placed under the Creative Commons Public Domain
// SPDX-FileCopyrightText: 2026 Antmicro
// SPDX-License-Identifier: CC0-1.0

class Element;
  rand bit [3:0] value;
  rand bit [3:0] left_value;
  rand bit [3:0] right_value;
  rand bit [8:0] if_else_value, ternary_value;
endclass

class Config;
  rand Element elements[3];
  rand bit select_a, select_b;
  bit choose_a, choose_b;
  rand bit [3:0] mode;

  function new;
    foreach (elements[i]) elements[i] = new;
  endfunction

  constraint c {
    select_a == choose_a;
    select_b == choose_b;
    if (select_a) mode == 8; else mode == 0;
    elements[0].value == 1;
    foreach (elements[i]) {
      if (i != 0) elements[i].value == 4'(elements[i-1].value + 1);
      if ((i != 0 && select_a) && select_b)
        elements[i].left_value == 4'(elements[i-1].value + 1);
      if (select_a && (select_b && i != 0))
        elements[i].right_value == 4'(elements[i-1].value + 2);
      if (i != 0 && select_a)
        elements[i].if_else_value == 9'h100 + 9'(elements[i-1].value);
      else elements[i].if_else_value == 9'h1a5;
      elements[i].ternary_value == ((i == 0 || !select_b) ? 9'h134
                                    : 9'h180 + 9'(elements[i-1].value));
    }
  }
endclass

module t;
  initial begin
    automatic Config cfg = new;
    for (int i = 0; i < 4; i++) begin
      cfg.choose_a = 1'(i);
      cfg.choose_b = 1'(i >> 1);
      if (cfg.randomize() == 0) $stop;
      if (cfg.mode != (cfg.choose_a ? 8 : 0)) $stop;
      foreach (cfg.elements[j]) begin
        if (cfg.elements[j].value != 4'(j + 1)) $stop;
        if (cfg.elements[j].if_else_value != (j != 0 && cfg.choose_a ? 9'h100 + 9'(j) : 9'h1a5)) $stop;
        if (cfg.elements[j].ternary_value != (j != 0 && cfg.choose_b ? 9'h180 + 9'(j) : 9'h134)) $stop;
      end
      if (cfg.choose_a && cfg.choose_b) begin
        for (int j = 1; j < 3; j++) begin
          if (cfg.elements[j].left_value != 4'(j + 1)) $stop;
          if (cfg.elements[j].right_value != 4'(j + 2)) $stop;
        end
        if (cfg.randomize() with { elements[1].left_value == 0; } != 0) $stop;
        if (cfg.randomize() with { elements[1].right_value == 0; } != 0) $stop;
      end else begin
        if (cfg.randomize() with {
          elements[1].left_value == 0;
          elements[1].right_value == 0;
        } == 0) $stop;
      end
    end
    $write("*-* All Finished *-*\n");
    $finish;
  end
endmodule
