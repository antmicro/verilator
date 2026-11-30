// DESCRIPTION: Verilator: Preserve packed variable writes through an interface modport.
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

interface channel;
  typedef struct packed {
    logic top;
    logic [64:0] middle;
    logic bottom;
  } word_t;
  word_t data;
  modport writer(output data);
endinterface

module producer(channel.writer bus, input bit clk, input bit enable, input bit [66:0] value);
  task automatic send(input bit [66:0] word);
    bus.data = word;
  endtask
  always @(posedge clk) begin
    if (enable) send(value);
    else bus.data.middle <= 'z;
  end
endmodule

module t;
  channel bus();
  bit clk, enable;
  bit [66:0] value;
  producer prod(bus, clk, enable, value);
  tri1 [66:0] high;
  tri0 [66:0] low;
  assign high = bus.data;
  assign low = bus.data;

  task automatic tick;
    #1;
    clk = 1;
    #1;
    clk = 0;
  endtask

  initial begin
    value = {1'b1, 65'h1_abcd_1234_9876_4321, 1'b0};
    enable = 1;
    tick();
    if (high !== value || low !== value) $stop;
    enable = 0;
    tick();
    if (high !== {1'b1, {65{1'b1}}, 1'b0} || low !== {1'b1, 66'b0}) $stop;
    enable = 1;
    value = 7;
    tick();
    if (high !== value || low !== value) $stop;
    $write("*-* All Finished *-*\n");
    $finish;
  end
endmodule
