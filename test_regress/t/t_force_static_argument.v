// DESCRIPTION: Verilator: Keep a static subroutine argument alive while a procedural driver uses it
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

interface Driver;
  function static void update_force(input bit install, input logic [95:0] val);
    if (install) force t.forced_value = val;
  endfunction

  function static void update_assign(input bit install, input logic [95:0] val);
    if (install) assign t.assigned_value = ~val;
  endfunction
endinterface

class Config;
  virtual Driver vif;
  function new(virtual Driver driver);
    vif = driver;
  endfunction
endclass

module t;
  logic [95:0] forced_value;
  logic [95:0] assigned_value;
  Driver drv();
  initial begin
    Config cfg;
    cfg = new(drv);
    cfg.vif.update_force(1, 96'h12345678_90abcdef_76543210);
    cfg.vif.update_assign(1, 96'h12345678_90abcdef_76543210);
    #1;
    if (forced_value !== 96'h12345678_90abcdef_76543210) $stop;
    if (assigned_value !== ~96'h12345678_90abcdef_76543210) $stop;
    cfg.vif.update_force(0, 96'h87654321_fedcba09_01234567);
    cfg.vif.update_assign(0, 96'h87654321_fedcba09_01234567);
    #1;
    if (forced_value !== 96'h87654321_fedcba09_01234567) $stop;
    if (assigned_value !== ~96'h87654321_fedcba09_01234567) $stop;
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
