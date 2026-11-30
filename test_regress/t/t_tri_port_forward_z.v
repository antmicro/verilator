// DESCRIPTION: Verilator: Forward a released net or variable through ordinary ports
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

module source(output wire p, sample, input bit en, value);
  assign p = en ? value : 1'bz;
  assign sample = p;
endmodule

module bidirectional(inout wire p, output wire sample, input bit en, value);
  assign p = en ? value : 1'bz;
  assign sample = p;
endmodule

module variable_source(output logic p, output wire sample, input bit en, value);
  assign p = en ? value : 1'bz;
  assign sample = p;
endmodule

module reader(input wire p, output wire sample);
  assign sample = p;
endmodule

module t;
  wire captured_done;
  captured_output_test captured(captured_done);
  bit en, value, ext_en, ext_value;
  wire [7:0] seen;
  for (genvar i = 0; i < 2; ++i) begin : probes
    wire pin, bus, variable_pin;
    source out_driver(pin, seen[4*i + 0], en, value);
    bidirectional bus_driver(bus, seen[4*i + 1], en, value);
    variable_source var_driver(variable_pin, seen[4*i + 2], en, value);
    reader input_reader(pin, seen[4*i + 3]);
    assign pin = ext_en ? ext_value : 1'bz;
    assign bus = ext_en ? ext_value : 1'bz;
    for (genvar j = 0; j < 4; ++j) begin
      if (i == 0) pulldown (seen[4*i + j]);
      else pullup (seen[4*i + j]);
    end
  end
  task automatic check(input bit [3:0] low, high);
    if (seen[3:0] !== low || seen[7:4] !== high)
      $fatal(1, "expected %b/%b, observed %b/%b", low, high, seen[3:0], seen[7:4]);
  endtask
  initial begin
    en = 1; value = 1; #1; check('1, '1);
    value = 0; #1; check('0, '0);
    en = 0; #1; check('0, '1);
    ext_en = 1; ext_value = 1; #1; check(4'b1011, '1);
    ext_value = 0; #1; check('0, 4'b0100);
    ext_en = 0; #1; check('0, '1);
    en = 1; value = 1; #1; check('1, '1);
    wait (captured_done);
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule

module capture(input bit clk, input wire [3:0] data, output logic [3:0] q);
  always @(posedge clk) q <= data;
endmodule
module relay(input wire [3:0] d, output wire [3:0] q);
  assign q = d;
endmodule
module captured_output_test(output bit done);
  bit clk;
  bit [3:0] mask;
  bit [3:0] value;
  wire [3:0] busin, observed;
  logic [3:0] stored;
  for (genvar i = 0; i < 4; ++i) begin
    assign busin[i] = mask[i] ? value[i] : 1'bz;
  end
  capture storage(clk, busin, stored);
  relay forward(stored, observed);
  task automatic check_value(input bit [3:0] expected_mask, expected_value);
    for (int i = 0; i < 4; ++i) begin
      if ((observed[i] === 1'bz) != !expected_mask[i])
        $fatal(1, "mask %x bit %0d, expected Z %b", expected_mask, i, !expected_mask[i]);
      if (expected_mask[i] && observed[i] !== expected_value[i])
        $fatal(1, "mask %x bit %0d, expected data %b", expected_mask, i, expected_value[i]);
    end
  endtask
  initial begin
    bit [3:0] last_mask, last_value;
    for (int m = 0; m < 16; ++m) begin
      mask = m[3:0];
      value = mask ^ 4'ha;
      #1;
      if (m != 0) check_value(last_mask, last_value);
      clk = 1;
      #1;
      check_value(mask, value);
      last_mask = mask;
      last_value = value;
      clk = 0;
      #1;
    end
    done = 1;
  end
endmodule
