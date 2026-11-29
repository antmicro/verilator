// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0
module rails(input bit drive, input bit [1:0] value);
  tri [1:0] raw;
  assign raw = drive ? value : 'z;
endmodule
module t;
  bit drive, gate, ix;
  bit [1:0] value;
  rails child(drive, value);
  tri outp;
  bufif1 b(outp, child.raw[ix], gate);
  initial begin
    for (int i = 0; i < 32; ++i) begin
      {drive, gate, ix, value} = 5'(i);
      #1;
      if ((drive && gate && outp !== value[ix]) || (!(drive && gate) && outp !== 1'bz))
        $fatal(1, "gate=%b drive=%b ix=%b value=%b observed=%b", gate, drive, ix, value, outp);
    end
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
