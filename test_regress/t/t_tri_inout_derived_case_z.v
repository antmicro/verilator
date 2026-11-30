// DESCRIPTION: Verilator: Verilog Test module
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

module receiver(inout wire pin, input bit clock, bypass, output bit saved, guarded);
  wire hold = bypass ? 1'b1 : pin;
  always @(negedge clock) begin
    if (hold !== 1'bz) saved = hold;
    if (hold !== 1'bz && guarded != hold) guarded = hold;
  end
endmodule

interface channel;
  struct packed { logic valid; logic [6:0] data; } value;
  modport source(output value);
endinterface

module register_byte(input bit clock, input logic [7:0] data, output logic [7:0] q);
  always_ff @(posedge clock) q <= data;
endmodule

module registered_source(input bit clock, input logic [7:0] data, channel.source ch);
  register_byte reg_byte(clock, data, {ch.value.valid, ch.value.data});
endmodule

module releasable_source(input bit enable, input wire [7:0] data, channel.source ch);
  assign ch.value = enable ? data : 'z;
endmodule

module select_lane(input wire [1:0][7:0] data, input bit index, output wire [7:0] selected);
  assign selected = data[index];
endmodule

module t;
  bit index, drive;
  logic [7:0] data;
  channel stored(), shared_bus();
  wire [1:0][7:0] lanes;
  wire [7:0] selected;
  bit clock, enable, level, bypass;
  wire pin = enable ? level : 1'bz;
  wire saved, guarded;
  receiver dut(pin, clock, bypass, saved, guarded);

  registered_source registered(clock, data, stored);
  releasable_source releasable(drive, data, shared_bus);
  assign lanes[0] = shared_bus.value;
  assign lanes[1] = stored.value;
  select_lane mux(lanes, index, selected);

  task automatic sample(input bit expected);
    #1; clock = 1;
    #1; clock = 0;
    #1;
    if (saved !== expected || guarded !== expected)
      $fatal(1, "saved=%b guarded=%b expected=%b", saved, guarded, expected);
  endtask
  initial begin
    enable = 1;
    sample(0);
    level = 1;
    sample(1);
    enable = 0;
    sample(1);
    level = 0;
    enable = 1;
    sample(0);
    enable = 0;
    bypass = 1;
    sample(1);
    bypass = 0;
    sample(1);
    data = 8'ha5;
    sample(1);
    if (selected !== 'z) $fatal(1, "released interface lane");
    index = 1;
    #1;
    if (selected !== 8'ha5) $fatal(1, "registered interface lane");
    index = 0;
    drive = 1;
    data = 8'h3c;
    #1;
    if (selected !== 8'h3c) $fatal(1, "driven interface lane");
    drive = 0;
    #1;
    if (selected !== 'z || lanes[1] !== 8'ha5) $fatal(1, "release after drive");
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
