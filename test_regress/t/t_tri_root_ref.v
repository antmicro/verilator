// DESCRIPTION: Verilator: Verilog Test module
//
// Test case #4: $root absolute hierarchical reference to tristate signal.
// A submodule reads a tristate signal from the top module via $root.
//
// This program is free software; you can redistribute it and/or modify it
// under the terms of either the GNU Lesser General Public License Version 3
// or the Perl Artistic License Version 2.0.
// SPDX-FileCopyrightText: 2026 Wilson Snyder
// SPDX-License-Identifier: LGPL-3.0-only OR Artistic-2.0

// verilog_format: off
`define stop $stop
`define checkh(gotv,expv) do if ((gotv) !== (expv)) begin $write("%%Error: %s:%0d:  got='h%x exp='h%x\n", `__FILE__,`__LINE__, (gotv), (expv)); `stop; end while(0);
// verilog_format: on

module sub_root_reader (
    output logic [7:0] val
);
  assign val = $root.t.root_bus;
endmodule

module t;
  tri [7:0] root_bus;
  logic root_we;
  logic [7:0] drive;
  assign root_bus = root_we ? drive : 8'hzz;

  logic [7:0] root_readback;
  sub_root_reader u_reader (.val(root_readback));

  // The same output can drive a variable or a net in its parent.
  wire [7:0] wire_readback;
  sub_root_reader u_wire (.val(wire_readback));

  initial begin
    drive = 8'hCC;
    #1;
    root_we = 1'b0;
    #1;
    `checkh(root_readback, 8'hzz);
    `checkh(wire_readback, 8'hzz);

    #1;
    root_we = 1'b1;
    #1;
    `checkh(root_readback, 8'hCC);
    `checkh(wire_readback, 8'hCC);

    drive = 8'b0z01_z1z0;
    #1;
    `checkh(root_readback, 8'b0z01_z1z0);
    `checkh(wire_readback, 8'b0z01_z1z0);
    if (root_readback[7] === 1'bz || wire_readback[7] === 1'bz) $stop;
    if (root_readback[6] !== 1'bz || wire_readback[6] !== 1'bz) $stop;

    #1;
    root_we = 1'b0;
    #1;
    `checkh(root_readback, 8'hzz);
    `checkh(wire_readback, 8'hzz);

    #1;
    $write("*-* All Finished *-*\n");
    $finish;
  end
endmodule
