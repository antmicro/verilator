// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0
module sensor(input wire p, output wire floating);
  assign floating = p === 1'bz;
endmodule
module channel(input wire p, output wire floating, constant_z, float_open);
  sensor mon(p, floating);
  sensor fixed(1'b0, constant_z);
  sensor nc(.p(),.floating(float_open));
endmodule
`unconnected_drive pull1
module pulled_sensor(input wire [4:0] p, output wire [4:0] value, output wire floating);
  assign value = p;
  assign floating = p === 5'bzzzzz;
endmodule
`nounconnected_drive

module t;
  wire [4:0] pulled;
  wire open_float, explicit_float;
  pulled_sensor open_input(.p(), .value(pulled), .floating(open_float));
  pulled_sensor z_input(.p(5'bzzzzz), .value(), .floating(explicit_float));
  initial begin
    #1;
    if (pulled !== 5'h1f || open_float || !explicit_float)
      $fatal(1, "unconnected_drive value=%b open=%b explicit_z=%b", pulled, open_float, explicit_float);
  end
  bit en,val;
  tri p;
  assign p = en ? val : 1'bz;
  wire floating, constant_z, float_open;
  channel ch(p,floating,constant_z,float_open);
  wire left, right, switch_float;
  assign (supply0, supply1) left = en ? val : 1'bz;
  tran (left, right);
  sensor switch_mon(left, switch_float);
  initial begin
    #1;
    if (!floating || !switch_float || constant_z || !float_open) $fatal(1,"initial float");
    en=1;
    #1;
    if (floating || switch_float || constant_z || !float_open) $fatal(1,"active zero");
    val=1;
    #1;
    if (floating || switch_float) $fatal(1,"active one");
    en=0;
    #1;
    if (!floating || !switch_float) $fatal(1,"release");
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
