// DESCRIPTION: Verilator: Resolve child drivers across unpacked output array ports
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

module driver(output wire [3:0] data, input bit en, input bit [3:0] val);
  assign data = en ? val : 'z;
endmodule

module socket(output wire [3:0] lanes[2], input bit [1:0] en);
  wire [3:0] copied[2];
  assign copied = lanes;
  driver a(lanes[0], en[0], 4'h3);
  driver b(lanes[1], en[1], 4'h6);
endmodule

module forward(output wire [3:0] lanes[7:6], input bit [1:0] en);
  socket s(lanes, en);
endmodule

module typed_socket(output logic [3:0] lanes[2], input bit [1:0] en);
  driver a(lanes[0], en[0], 4'h3);
  driver b(lanes[1], en[1], 4'h6);
endmodule

module t(output wire [3:0] plain[2]);
  bit [1:0] en;
  socket unmixed(plain, en);
  wire [3:0] resolved[9:8];
  forward fwd(resolved, en);
  assign (weak0, weak1) resolved[9] = 4'ha;
  assign (weak0, weak1) resolved[8] = 4'h5;
  wire [3:0] variable_out[2];
  typed_socket typed(variable_out, en);
  assign (weak0, weak1) variable_out[0] = 4'ha;
  assign (weak0, weak1) variable_out[1] = 4'h5;

  initial begin
    for (int step = 0; step < 4; ++step) begin
      en = 2'(step);
      #1;
      for (int i = 0; i < 2; ++i) begin
        logic [3:0] driven, expected;
        driven = i == 1 ? 4'h6 : 4'h3;
        expected = en[i] ? driven : (i == 1 ? 4'h5 : 4'ha);
        if (en[i] ? plain[i] !== driven : !(plain[i] === 4'bzzzz)) $stop;
        if (resolved[9-i] !== expected) $stop;
        if (fwd.lanes[7-i] !== expected || fwd.s.lanes[i] !== expected) $stop;
        if (fwd.s.copied[i] !== expected) $stop;
        if (en[i] ? unmixed.copied[i] !== driven : !(unmixed.copied[i] === 4'bzzzz)) $stop;
        if (variable_out[i] !== expected) $stop;
        // The variable output drives the parent but retains its own local value.
        if (en[i] ? typed.lanes[i] !== driven : !(typed.lanes[i] === 4'bzzzz)) $stop;
      end
    end
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
