// DESCRIPTION: Check the drive mask on hierarchical reads of interface input ports.
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

interface pins #(parameter WIDTH = 1) (input wire [WIDTH-1:0] value);
endinterface

module relay #(parameter WIDTH = 1) (input wire [WIDTH-1:0] value);
  pins #(WIDTH) bus(value);
endmodule

module t;
  bit enabled;
  bit [66:0] data;
  wire [66:0] line = enabled ? data : 'z;
  relay #(67) driven(data);
  relay #(67) releasable(line);
  wire fixed_is_z = driven.bus.value === {67{1'bz}};
  wire floating_is_z = releasable.bus.value === {67{1'bz}};

  initial begin
    #1;
    if (fixed_is_z || !floating_is_z) $stop;
    data = '1;
    enabled = 1;
    #1;
    if (fixed_is_z || floating_is_z || releasable.bus.value !== data) $stop;
    enabled = 0;
    #1;
    if (fixed_is_z || !floating_is_z) $stop;
    $write("*-* All Finished *-*\n");
    $finish;
  end
endmodule
