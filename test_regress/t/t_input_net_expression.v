// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0
module device #(parameter logic [1:0] DEFAULT = 2'b11)
  (input wire [1:0] pin = DEFAULT, input bit en, input bit [1:0] data,
   output wire [1:0] observed);
  assign pin = en ? data : 2'bzz;
  assign observed = pin;
endmodule
interface locally_driven_if(input wire pin, input bit enable);
  assign (supply1, supply0) pin = enable ? 1'b1 : 1'bz;
endinterface
module t;
  bit from_parent, from_child, replicate_bit;
  logic interface_source = 0;
  locally_driven_if local_if(interface_source, from_child);
  bit [1:0] operands;
  function automatic bit low_bit(input bit [1:0] value);
    return value[0];
  endfunction
  locally_driven_if sum_if(operands[0] + operands[1], from_child);
  locally_driven_if inverse_if(~operands[1], from_child);
  locally_driven_if call_if(low_bit(operands), from_child);
  locally_driven_if select_if(operands[from_parent], from_child);
  wire [1:0] source_net = operands;
  locally_driven_if net_select_if(source_net[from_parent], from_child);
  bit [1:0] variable_data, child_data;
  tri [1:0] net;
  wire [1:0] expr_read, constant_read, variable_read, replicate_read, concat_read, net_read;
  wire [1:0] default_read, selected_default_read, open_read, ordered_read;
  device omitted_in(.en(1'b0), .data(child_data), .observed(default_read));
  device #(.DEFAULT(2'b10)) selected_in(.en(1'b0), .data(child_data), .observed(selected_default_read));
  device ordered_in(, 1'b0, child_data, ordered_read);
  device open_in(.pin(), .en(from_child), .data(child_data), .observed(open_read));
  assign net = from_parent ? 2'b10 : 2'bzz;
  device expr_in(from_parent ? 2'b10 : 2'bzz, from_child, child_data, expr_read);
  device net_in(net, from_child, child_data, net_read);
  device const_in(2'b01, 1'b0, child_data, constant_read);
  device variable_in(variable_data, 1'b0, child_data, variable_read);
  device replicate_in({2{replicate_bit}}, 1'b0, child_data, replicate_read);
  device concat_in({~operands[0], operands[1]}, 1'b0, child_data, concat_read);
  initial begin
    from_parent = 1;
    operands = 2'b10;
    variable_data = 2'b01;
    #1;
    if (default_read !== 3 || selected_default_read !== 2 || ordered_read !== 3
        || open_in.pin !== 2'bzz)
      $fatal(1, "omitted and open inputs");
    if ({sum_if.pin, inverse_if.pin, call_if.pin, select_if.pin} !== 4'b1001 || concat_read !== 3)
      $fatal(1, "evaluate input expressions");
    if (net_select_if.pin !== 1) $fatal(1, "read selected net");
    if (constant_read !== 1 || variable_read !== 1 || replicate_read !== 0
          || expr_read !== 2 || net_read !== 2) $fatal(1, "read parent");
    from_parent = 0; from_child = 1; child_data = 2'b01;
    variable_data = 2'b10; replicate_bit = 1;
    #1;
    if (open_read !== 1) $fatal(1, "drive open input");
    if (net_select_if.pin !== 1 || source_net !== operands) $fatal(1, "private selected drive");
    if (local_if.pin !== 1 || interface_source !== 0) $fatal(1, "interface local drive");
    if ({sum_if.pin, inverse_if.pin, call_if.pin, select_if.pin} !== 4'b1111
        || operands !== 2'b10) $fatal(1, "local drive must not change expression operands");
    if (expr_read !== 1 || net !== 1 || net_read !== 1 || variable_data !== 2
          || variable_read !== 2 || replicate_read !== 3) $fatal(1, "local drive");
    from_child = 0;
    operands = 2'b11;
    #1;
    if (open_in.pin !== 2'bzz) $fatal(1, "release open input");
    if (net_select_if.pin !== 1 || source_net !== operands) $fatal(1, "release selected drive");
    if (local_if.pin !== 0) $fatal(1, "interface release");
    if ({sum_if.pin, inverse_if.pin, call_if.pin, select_if.pin} !== 4'b0011 || concat_read !== 1)
      $fatal(1, "resample input expressions");
    if (net !== 2'bzz || expr_in.pin !== 2'bzz) $fatal(1, "release");
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
