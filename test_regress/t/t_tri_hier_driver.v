// DESCRIPTION: Verilator: Verilog Test module
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 Antmicro
// SPDX-License-Identifier: CC0-1.0

module leaf(input bit weak_on);
  tri [3:0] data;
  assign (weak0, weak1) data = weak_on ? 4'b0110 : 4'bz;
endmodule

module branch(input bit weak_on);
  leaf child(weak_on);
endmodule

module input_sink(input wire [3:0] pin, output wire [3:0] value, floating);
  assign value = pin;
  for (genvar i = 0; i < 4; ++i) assign floating[i] = pin[i] === 1'bz;
endmodule

module t;
  bit weak_on, first_on, second_on;
  branch left(weak_on), right(weak_on), floating(weak_on);
  assign left.child.data = first_on ? 4'b1z00 : 4'bz;
  assign left.child.data = second_on ? 4'bz0zz : 4'bz;
  assign right.child.data = first_on ? 4'b1001 : 4'bz;
  wire [3:0] open_value, open_z, expr_value, expr_z, mixed_value, mixed_z, idle_z;
  input_sink open_pin(.pin(), .value(open_value), .floating(open_z));
  input_sink expr_pin(.pin({4{weak_on}} ^ 4'ha), .value(expr_value), .floating(expr_z));
  input_sink idle_pin(.pin(), .value(), .floating(idle_z));
  input_sink mixed_pin(.pin({2'bzz, weak_on, 1'b1}), .value(mixed_value), .floating(mixed_z));
  /* verilator lint_off ASSIGNIN */
  assign open_pin.pin = first_on ? 4'b0101 : 4'bz;
  assign mixed_pin.pin = second_on ? 4'b10zz : 4'bz;
  /* verilator lint_on ASSIGNIN */
  task automatic check_inputs;
    if (open_z !== (first_on ? 4'h0 : 4'hf) || (first_on && open_value !== 4'h5)) $stop;
    if (expr_value !== ({4{weak_on}} ^ 4'ha) || expr_z !== 0 || idle_z !== 4'hf) $stop;
    if (mixed_z !== (second_on ? 4'h0 : 4'hc) || mixed_value[1:0] !== {weak_on, 1'b1}
        || (second_on && mixed_value[3:2] !== 2'b10)) $stop;
  endtask
  initial begin
    #1;
    check_inputs();
    if (left.child.data !== 4'bz || floating.child.data !== 4'bz) $stop;
    weak_on = 1;
    first_on = 1;
    #1;
    check_inputs();
    if (left.child.data !== 4'b1100 || right.child.data !== 4'b1001) $stop;
    if (floating.child.data !== 4'b0110) $stop;
    second_on = 1;
    #1;
    check_inputs();
    if (left.child.data !== 4'b1000) $stop;
    first_on = 0;
    #1;
    if (left.child.data !== 4'b0010 || right.child.data !== 4'b0110) $stop;
    weak_on = 0;
    second_on = 0;
    #1;
    check_inputs();
    if (left.child.data !== 4'bz || right.child.data !== 4'bz) $stop;
    $write("*-* All Finished *-*\n");
    $finish;
  end
endmodule

`ifdef TEST_UPWARD
module upward_source(input wire enable);
  assign upward_target.data = enable ? 1'b1 : 1'bz;
endmodule

module upward_target(input wire enable, output wire sampled);
  tri data;
  upward_source child(enable);
  assign sampled = data;
endmodule
`endif
