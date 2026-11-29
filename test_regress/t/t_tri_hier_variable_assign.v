// DESCRIPTION: Verilator: Preserve high impedance on a variable driven through hierarchy
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

module leaf(output wire [2:0] value);
  reg [2:0] pin;
  tri1 [2:0] bus;
  assign bus = pin;
  assign value = bus;
endmodule

module two_state_leaf(output wire value);
  bit pin;
  tri1 bus;
  assign bus = pin;
  assign value = bus;
endmodule

module source(input bit [2:0] enables, input bit [2:0] data, output wire [2:0] pins);
  for (genvar i = 0; i < 3; ++i) begin
    assign pins[i] = enables[i] ? data[i] : 1'bz;
  end
endmodule

module local_source(input bit enable);
  reg a, b;
  assign a = enable ? 1'b0 : 1'bz;
  assign b = enable ? 1'b1 : 1'bz;
endmodule

module t;
  bit [2:0] enables, data;
  wire [2:0] pins, east_value, west_value;
  wire two_state_value;
  tri1 [1:0] local_pins;
  local_source local_driver(enables[0]);
  assign local_pins = {local_driver.a, local_driver.b};
  source src(enables, data, pins);
  leaf east(east_value), west(west_value), idle(.value());
  wire [2:0] selected_value;
  leaf selected(selected_value);
  assign selected.pin[0] = enables[0] ? data[0] : 1'bz;
  assign selected.pin[2:1] = enables[2] ? data[2:1] : 2'bzz;
  two_state_leaf binary_pin(two_state_value);
  assign east.pin = pins;
  assign west.pin = enables[0] ? data : 3'bzzz;
  assign binary_pin.pin = enables[0] ? data[0] : 1'bz;

`ifdef CONFLICT
  assign east.pin = data;
`endif

  initial begin
    #1;
    if (east_value !== 7 || west_value !== 7 || two_state_value !== 0) $stop;
    if (selected_value !== 3'b111) $stop;
    if (idle.pin === 3'bzzz || local_pins !== 2'b11) $stop;
    enables = 3'b101;
    data = 3'b100;
    #1;
    if (east_value !== 3'b110 || west_value !== 3'b100 || two_state_value !== 0) $stop;
    if (selected_value !== 3'b100) $stop;
    if (local_pins !== 2'b01) $stop;
    data = 3'b011;
    #1;
    if (east_value !== 3'b011 || west_value !== 3'b011 || two_state_value !== 1) $stop;
    if (selected_value !== 3'b011) $stop;
    enables = 0;
    #1;
    if (east_value !== 7 || west_value !== 7 || two_state_value !== 0) $stop;
    if (selected_value !== 3'b111) $stop;
    if (local_pins !== 2'b11) $stop;
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
