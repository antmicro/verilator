// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

module child (
    input  wire drive,
    output wire value,
    output wire high_z
);
  // The child senses its own output net through a port connected to its parent.
  assign value = drive;
  assign high_z = (value === 1'bz);
endmodule

module t (
    input  wire drive,
    output wire high_z
);
  wire value;
  child c (.drive(drive), .value(value), .high_z(high_z));
endmodule

module testbench;
  bit enabled;
  bit data;
  wire high_z;
  logic [3:0] observed;

  t dut(.drive(enabled ? data : 1'bz), .high_z(high_z));

  initial begin
    #1;
    observed[3] = high_z;
    enabled = 1;
    #1;
    observed[2] = high_z;
    data = 1;
    #1;
    observed[1] = high_z;
    enabled = 0;
    #1;
    observed[0] = high_z;
    $display("Output high impedance: %b", observed);
    if (observed !== 4'b1001) $fatal(1, "Incorrect drive state");
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
