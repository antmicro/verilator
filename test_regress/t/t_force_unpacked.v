// DESCRIPTION: Verilator: Verilog Test module
//
// This file ONLY is placed under the Creative Commons Public Domain
// SPDX-FileCopyrightText: 2025 Antmicro
// SPDX-License-Identifier: CC0-1.0

// verilog_format: off
`define stop $stop
`define checkh(gotv,expv) do if ((gotv) !== (expv)) begin $write("%%Error: %s:%0d:  got='h%x exp='h%x\n", `__FILE__,`__LINE__, (gotv), (expv)); `stop; end while(0)
`define checkr(gotv,expv) do if ((gotv) != (expv)) begin $write("%%Error: %s:%0d:  got=%f exp=%f\n", `__FILE__,`__LINE__, (gotv), (expv)); `stop; end while(0);
// verilog_format: on

module t (
    input clk
);

  integer cyc = 0;

  typedef union packed {
    int x;
    bit [31:0] y;
  } union_t;

  logic logic_arr[2][-2:2][-3:-5];
  int int_arr[-1:2][1][3];
  bit [5:0] bit_arr[5];
  union_t union_arr[4];
  real real_arr[2][1][3];

  logic [3:0] driven_arr[3];
  bit drive;
  logic [3:0] pin_arr[3];

  force_source u_source (drive, pin_arr[1]);

  assign bit_arr[2][3] = 1;
  assign driven_arr[1] = drive ? 4'b0110 : 4'b1001;

  // Test loop
  always @(posedge clk) begin
    cyc <= cyc + 1;
    if (cyc == 0) begin
      pin_arr[2] <= 4'h2;
      logic_arr[0][2][-4] <= 1;
      int_arr[0][0][2] <= 1;
      union_arr[1].x <= 1;
      real_arr[0][0][1] <= 1;
    end
    else if (cyc == 1) begin
      `checkh(logic_arr[0][2][-4], 1);
      `checkh(int_arr[0][0][2], 1);
      `checkh(bit_arr[2][3], 1);
      `checkh(union_arr[1].x, 1);
      `checkr(real_arr[0][0][1], 1);
    end
    else if (cyc == 2) begin
      force logic_arr[0][2][-4] = 0;
      force int_arr[0][0][2] = 0;
      force bit_arr[2][3] = 0;
      force driven_arr[1][1:0] = 2'b11;
      force pin_arr[1][1:0] = 2'bz0;
      force pin_arr[2] = 4'h5;
      force union_arr[1].y = 2;
      force real_arr[0][0][1] = 0;
    end
    else if (cyc == 3) begin
      `checkh(logic_arr[0][2][-4], 0);
      logic_arr[0][2][-4] <= 1;
      `checkh(int_arr[0][0][2], 0);
      int_arr[0][0][2] <= 1;
      `checkh(bit_arr[2][3], 0);
      `checkh(driven_arr[1], 4'b1011);
      `checkh(pin_arr[1], 4'b10z0);
      drive <= 1;
      `checkh(union_arr[1].x, 2);
      union_arr[1].x <= 3;
      `checkr(real_arr[0][0][1], 0);
      real_arr[0][0][1] <= 2;
    end
    else if (cyc == 4) begin
      `checkh(logic_arr[0][2][-4], 0);
      `checkh(int_arr[0][0][2], 0);
      `checkh(union_arr[1].y, 2);
      `checkr(real_arr[0][0][1], 0);
    end
    else if (cyc == 5) begin
      release logic_arr[0][2][-4];
      release int_arr[0][0][2];
      release bit_arr[2][3];
      release driven_arr[1][1:0];
      release pin_arr[1][1:0];
      release pin_arr[2];
      `checkh(pin_arr[cyc - 4], 4'bz110);
      `checkh(pin_arr[2], 4'h5);
      `checkh(driven_arr[1], 4'b0110);
      `checkh(driven_arr[cyc - 4], 4'b0110);
      if (driven_arr[cyc - 4] === 4'bzzzz) $stop;
      `checkh(bit_arr[2][3], 1);
      release union_arr[1].x;
      release real_arr[0][0][1];
    end
    else if (cyc == 6) begin
      `checkh(logic_arr[0][2][-4], 0);
      logic_arr[0][2][-4] <= 1;
      `checkh(int_arr[0][0][2], 0);
      int_arr[0][0][2] <= 1;
      `checkh(bit_arr[2][3], 1);
      `checkh(union_arr[1].x, 2);
      union_arr[1].y <= 4;
      `checkr(real_arr[0][0][1], 0);
      real_arr[0][0][1] <= 3;
    end
    else if (cyc == 7) begin
      `checkh(logic_arr[0][2][-4], 1);
      `checkh(int_arr[0][0][2], 1);
      `checkh(union_arr[1].x, 4);
      `checkr(real_arr[0][0][1], 3);
    end
    else if (cyc == 8) begin
      $write("*-* All Finished *-*\n");
      $finish;
    end
  end
endmodule

module force_source (
    input bit drive,
    output wire [3:0] value
);
  assign value = drive ? 4'bz110 : 4'b10z1;
endmodule
