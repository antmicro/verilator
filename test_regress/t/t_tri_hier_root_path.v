// DESCRIPTION: Verilator: Tristate drivers using top-qualified and rooted paths
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

module target(output wire sample);
  tri1 line;
  assign sample = line;
endmodule

module device(input bit drive, inout wire pin);
  assign pin = drive ? 1'b0 : 1'bz;
endmodule

module t;
  bit [5:0] drive;
  wire [5:0] sample;
  if (1) begin : bank
    target a(sample[0]), b(sample[1]), c(sample[2]);
    target d(sample[3]), e(sample[4]), f(sample[5]);
  end
  device a(drive[0], bank.a.line);
  device b(drive[1], t.bank.b.line);
  device c(drive[2], $root.t.bank.c.line);
  assign bank.d.line = drive[3] ? 1'b0 : 1'bz;
  assign t.bank.e.line = drive[4] ? 1'b0 : 1'bz;
  assign $root.t.bank.f.line = drive[5] ? 1'b0 : 1'bz;

  initial begin
    #1;
    if (sample !== '1) $stop;
    for (int i = 0; i < 6; ++i) begin
      drive = 6'b1 << i;
      #1;
      if (sample !== ~drive) $stop;
    end
    drive = '0;
    #1;
    if (sample !== '1) $stop;
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
