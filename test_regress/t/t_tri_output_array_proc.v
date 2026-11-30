// DESCRIPTION: Verilator: Preserve sampled drive masks on unpacked output elements
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

module sampled (
    input bit clk, write_en, clear, input int slot, input wire [3:0] pin,
    output logic [3:0] data[2]
);
  always @(posedge clk) begin
    if (clear) data <= '{default: '0};
    else if (write_en) data[slot] <= pin;
  end
endmodule

module comb (
    input wire [3:0] pin, input int slot,
    output logic [3:0] data[2], output bit immediate
);
  always_comb begin
    data = '{default: '0};
    data[slot] = pin;
    immediate = data[slot] === 4'bz0z1;
  end
endmodule

module lane_mux (
    input wire [7:0] packed_bits, input wire [3:0] alternate[2],
    input bit select_lanes, slot, output logic [3:0] data[2], observed
);
  logic [3:0] lanes[2];
  for (genvar i = 0; i < 2; ++i) assign lanes[i] = packed_bits[4*i+:4];
  always_comb for (int i = 0; i < 2; ++i) data[i] = select_lanes ? lanes[i] : alternate[i];
  always_comb observed = lanes[slot];
endmodule

module t;
  bit clk, write_en, clear;
  int slot;
  bit [3:0] en, value;
  wire [3:0] pin;
  for (genvar i = 0; i < 4; i++) assign pin[i] = en[i] ? value[i] : 1'bz;
  wire [3:0] data[2];
  assign (weak0, weak1) data[0] = 4'ha;
  assign (weak0, weak1) data[1] = 4'h5;
  sampled s(.*);
  wire [3:0] combinational[2];
  wire immediate;
  comb c(pin, slot, combinational, immediate);
  wire [3:0] alternate[2] = '{4'h2, 4'hf};
  logic [3:0] selected[2];
  wire [3:0] observed;
  lane_mux m({4'h6, pin}, alternate, write_en, slot[0], selected, observed);
  wire [3:0] checksum = selected[0] ^ selected[1];
  task automatic tick;
    #1 clk = 1;
    #1 clk = 0;
  endtask
  initial begin
    clear = 1;
    tick();
    if (data[0] !== 4'h0 || data[1] !== 4'h0) $stop;
    if (checksum !== 4'hd || observed !== 4'bzzzz) $stop;
    clear = 0;
    write_en = 1;
    en = 4'b0011;
    value = 4'b1111;
    slot = 1;
    tick();
    if (s.data[1] !== 4'bzz11 || data[1] !== 4'b0111 || data[0] !== 4'b0000) $stop;
    if (observed !== 4'h6) $stop;
    en = '1;
    value = 4'hd;
    slot = 0;
    tick();
    if (s.data[1] !== 4'bzz11 || data[0] !== 4'hd) $stop;
    if (checksum !== 4'hb || observed !== 4'hd) $stop;
    force pin = 4'bz0z1;
    tick();
    if (s.data[0] !== 4'bz0z1 || data[0] !== 4'b1011) $stop;
    if (!immediate || combinational[slot] !== 4'bz0z1) $stop;
    if (observed !== 4'bz0z1) $stop;
    release pin;
    write_en = 0;
    tick();
    if (s.data[0] !== 4'bz0z1 || data[1] !== 4'b0111) $stop;
    clear = 1;
    tick();
    if (s.data[0] !== 4'b0000 || s.data[1] !== 4'b0000) $stop;
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
