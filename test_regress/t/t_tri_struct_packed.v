// DESCRIPTION: Verilator: Verilog Test module
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2024 Antmicro Ltd
// SPDX-License-Identifier: CC0-1.0

typedef struct packed {logic x;} p_struct_t;

module p_mh (
    inout p_struct_t p_i,
    inout p_struct_t p_o
);
  assign p_o.x = p_i.x;
endmodule

typedef union packed {
  logic [7:0] raw;
  struct packed {logic [3:0] high, low;} parts;
} address_t;

typedef struct packed {
  address_t address;
  logic [7:0] error_address;
  logic error;
} reply_t;

module decoder(input wire [7:0] address, output reply_t reply);
  wire in_range = reply.address.parts.high == 4'h8;
  always_comb begin
    reply.address.raw = address;
    {reply.error_address, reply.error} = '0;
    if (!in_range) {reply.error_address, reply.error} = {reply.address.raw, 1'b1};
  end
endmodule

module t;
  wire p_struct_t p_i, p_o;
  p_struct_t drive;
  assign p_i = drive;

  p_mh p_mh (
      p_i,
      p_o
  );

  bit drive_address;
  bit [7:0] address;
  wire [7:0] bus = drive_address ? address : 'z;
  wire reply_t reply;
  decoder d(bus, reply);

  task automatic check_address(input bit [7:0] value, input bit error);
    address = value;
    #1;
    if (reply.address.raw !== value || reply.error !== error
        || reply.error_address !== (error ? value : 8'h0))
      $fatal(1, "address=%h error=%b reply=%h", value, error, reply);
  endtask

  // Issue #4925: both transitions must cross the packed inout ports.
  task automatic check(input bit expected);
    drive.x = expected;
    #1;
    if (p_o.x !== expected) $fatal(1, "p_o.x=%b expected=%b", p_o.x, expected);
  endtask

  initial begin
    check(0);
    check(1);
    check(0);
    if (reply.address.raw !== 8'hzz) $fatal(1, "expected floating address");
    drive_address = 1;
    check_address(8'h21, 1);
    check_address(8'h85, 0);
    check_address(8'h90, 1);
    drive_address = 0;
    #1;
    if (reply.address.raw !== 8'hzz) $fatal(1, "expected released address");
    $write("*-* All Finished *-*\n");
    $finish;
  end
endmodule
