// DESCRIPTION: Verilator: Select a procedural continuous driver when the statement executes
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

interface force_if;
  task automatic choose(bit all_ones);
    if (all_ones) force t.constant_target = '1;
    else force t.constant_target = '0;
  endtask
endinterface

module t;
  force_if vif();
  wire [7:0] constant_target = 8'h12;
  bit select_first;
  byte first, second;
  wire [7:0] forced = 8'ha5;
  reg [7:0] assigned;

  task automatic choose_drivers();
    if (select_first) force forced = first;
    else force forced = second;
    if (select_first) assign assigned = first;
    else assign assigned = second;
  endtask

  initial begin
    virtual force_if handle;
    handle = vif;
    first = 'h21;
    second = 'h43;
    select_first = 1;
    handle.choose(select_first);
    choose_drivers();
    #1;
    if (constant_target !== '1 || forced !== 'h21 || assigned !== 'h21) $stop;
    select_first = 0;
    first = 'h65;
    second = 'h87;
    #1;
    if (constant_target !== '1 || forced !== 'h65 || assigned !== 'h65) $stop;
    handle.choose(select_first);
    choose_drivers();
    #1;
    if (constant_target !== '0 || forced !== 'h87 || assigned !== 'h87) $stop;
    select_first = 1;
    first = 'h98;
    second = 'hba;
    #1;
    if (constant_target !== '0 || forced !== 'hba || assigned !== 'hba) $stop;
    release constant_target;
    release forced;
    deassign assigned;
    #1;
    if (constant_target !== 'h12 || forced !== 'ha5 || assigned !== 'hba) $stop;
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
