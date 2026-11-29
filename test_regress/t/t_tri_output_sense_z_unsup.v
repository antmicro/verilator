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
