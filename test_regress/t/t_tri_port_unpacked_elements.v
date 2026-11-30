// DESCRIPTION: Verilator: Resolve output drivers on unpacked array elements
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

module element_driver(output wire [3:0] observed, input bit en, input bit [3:0] data);
  assign observed = en ? data : 4'bzzzz;
endmodule

module element_pull(output wire [8:0] pad);
  pullup (pad);
endmodule

module observer(input integer index, output bit floating, output logic [3:0] value);
  always_comb begin
    floating = t.words[index] === 4'bzzzz;
    value = t.words[index];
  end
endmodule

module continuous_lanes(output bit done);
  wire [3:0] lanes[-1:1][4:5];
  bit upper, lower;
  int row, col;
  for (genvar r=-1; r<=1; ++r) begin
    for (genvar c=4; c<=5; ++c) begin
      localparam bit [3:0] VALUE = 4'(2*(r+1)+c);
      assign lanes[r][c][3:2] = upper ? VALUE[3:2] : 2'bzz;
      assign lanes[r][c][1:0] = lower ? VALUE[1:0] : 2'bzz;
    end
  end
  initial begin
    for (int step=0; step<4; ++step) begin
      {upper, lower} = 2'(step);
      for (int r=-1; r<=1; ++r) begin
        for (int c=4; c<=5; ++c) begin
          automatic bit [3:0] expected = 4'(2*(r+1)+c);
          row = r;
          col = c;
          #1;
          if (upper ? lanes[row][col][3:2] !== expected[3:2] : lanes[row][col][3:2] !== 2'bzz)
            $fatal(1, "upper lane %d %d step %d", row, col, step);
          if (lower ? lanes[row][col][1:0] !== expected[1:0] : lanes[row][col][1:0] !== 2'bzz)
            $fatal(1, "lower lane %d %d step %d", row, col, step);
        end
      end
    end
    done = 1;
  end
endmodule

module paired_lane_source(input bit en, output wire [3:0] net_lanes[2],
                          output logic [3:0] var_lanes[2], output bit net_z, var_z);
  for (genvar i=0; i<2; ++i) begin
    localparam logic [3:0] VALUE = 4'(i+3);
    element_driver drive(net_lanes[i], en, VALUE);
    assign var_lanes[i] = en ? VALUE : 'z;
  end
  assign net_z = net_lanes[0] === 'z;
  assign var_z = var_lanes[0] === 'z;
endmodule

module paired_lanes(output bit done);
  bit en;
  // Each first element has a second driver on the parent wire.
  // verilator lint_off MULTIDRIVEN
  wire [3:0] nets[7:6], vars[7:6];
  // verilator lint_on MULTIDRIVEN
  wire net_z, var_z, open_net_z, open_var_z;
  paired_lane_source connected(en, nets, vars, net_z, var_z);
  paired_lane_source open_ports(!en, , , open_net_z, open_var_z);
  assign nets[7] = 4'd3;
  assign vars[7] = 4'd3;
  initial begin
    for (int step=0; step<4; ++step) begin
      en = step[0];
      #1;
      if (nets[7] !== 3 || vars[7] !== 3 || net_z || var_z !== !en) $stop;
      if (open_net_z !== en || open_var_z !== en) $stop;
      if (en ? (nets[6] !== 4 || vars[6] !== 4) : (nets[6] !== 'z || vars[6] !== 'z)) $stop;
    end
    done = 1;
  end
endmodule

module bus_source(input bit [1:0] data, output wire [1:0] bus);
  assign bus = data;
endmodule

module bus_sink(input wire [1:0] bus, input bit lane, output wire value);
  wire elements[2];
  for (genvar i=0; i<2; ++i) assign elements[i] = bus[i];
  assign value = elements[lane];
endmodule

module t;
  wire lanes_done, paired_done;
  paired_lanes pairs(paired_done);
  continuous_lanes continuous(lanes_done);
  wire [3:0] words[-1:-3];
  wire [3:0] reversed[4:6] = words;
  wire [3:0] mirror[-1:-3] = reversed;
  wire [3:0] ascending[4:6];
  logic [3:0] values[3];
  bit [2:0] en;
  integer index;
  wire floating;
  wire [3:0] value;
  wire [1:0] forwarded;
  wire selected;
  bus_source src(en[1:0], forwarded);
  bus_sink dst(forwarded, en[2], selected);
  observer probe(index, floating, value);
  element_driver first(words[-3], en[0], 4'ha);
  element_driver second(words[-3], en[1], 4'ha);
  element_driver third(words[-1], en[2], 4'h3);
  assign (weak0,weak1) words[-3] = 4'h5;
  element_driver bottom(ascending[4], en[0], 4'h6);
  element_driver topmost(ascending[6], en[2], 4'h9);
  element_driver var_port(values[0], en[2], 4'h9);
  element_driver disconnected(.observed(), .en(en[0]), .data(4'h7));
  wire [3:0] continuous_only[3];
  assign continuous_only[0] = en[0] ? 4'ha : 'z;
  assign continuous_only[0] = en[1] ? 4'ha : 'z;
  assign continuous_only[1] = 4'h3;
  assign continuous_only[2] = disconnected.observed;
  wire [8:0] pulled_words[1:0];
  element_pull pull_lane(pulled_words[0]);
  assign pulled_words[0] = en[0] ? 9'h123 : 'z;
  initial begin
    logic [3:0] expected;
    bit driven;
    for (int step=0; step<8; ++step) begin
      en = 3'(step);
      values[1] = 4'(step + 1);
      values[2] = 4'(step + 2);
      index = 1 + (step & 1);
      if (values[index] !== 4'(step + index)) $stop;
      for (int lane=-3; lane<=-1; ++lane) begin
        index = lane;
        #1;
        if (selected !== (en[2] ? en[1] : en[0])) $stop;
        driven = lane == -3 || (lane == -1 && en[2]);
        expected = lane == -3 ? ((en[0] || en[1]) ? 4'ha : 4'h5) : 4'h3;
        if (driven ? (mirror[index] !== expected) : !(mirror[index] === 4'bzzzz))
          $fatal(1,"array: step %d index %d observed %h",step,index,mirror[index]);
        if (driven ? (reversed[3-index] !== expected) : !(reversed[3-index] === 4'bzzzz))
          $fatal(1,"reverse step %d index %d",step,index);
        if (floating != !driven || (driven && value !== expected))
          $fatal(1,"hierarchical: step %d index %d floating %d value %h",step,index,floating,value);
        if ((en[0] ? ascending[4] !== 4'h6 : !(ascending[4] === 4'bzzzz))
            || (en[2] ? ascending[6] !== 4'h9 : !(ascending[6] === 4'bzzzz)))
          $fatal(1,"ascending: step %d",step);
        if (en[2] ? values[0] !== 4'h9 : !(values[0] === 4'bzzzz)) $stop;
      end
      for (int i = 0; i < 2; ++i) begin
        if (i == 1 || en[0] || en[1]) begin
          if (continuous_only[i] !== (i == 1 ? 4'h3 : 4'ha)) $stop;
        end else if (!(continuous_only[i] === 4'bzzzz)) $stop;
      end
      if (en[0] ? continuous_only[2] !== 4'h7 : !(continuous_only[2] === 4'bzzzz)) $stop;
      if (pulled_words[0] !== (en[0] ? 9'h123 : 9'h1ff))
        $fatal(1,"pull on constant unpacked element: step %d", step);
    end
    en = 3'b100;
    force words[-1] = 4'bzzzz;
    force words[-3] = 4'hd;
    index = -3;
    if (words[index] !== 4'hd || !(words[-1] === 4'bzzzz)) $stop;
    #1;
    if (!(mirror[-1] === 4'bzzzz) || mirror[-3] !== 4'hd) $stop;
    release words[-3];
    if (words[index] !== 4'h5) $stop;
    #1;
    if (mirror[-3] !== 4'h5 || !(mirror[-1] === 4'bzzzz)) $stop;
    release words[-1];
    index = -1;
    if (words[index] !== 4'h3) $stop;
    #1;
    if (mirror[-1] !== 4'h3) $stop;
    wait (lanes_done && paired_done);
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
