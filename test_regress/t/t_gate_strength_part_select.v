// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0
module t;
  tri [8:3] bus;
  bit en, strong_en;
  bit [2:0] value;
  assign (pull1,pull0) bus[6:4] = en ? value : 3'bzzz;
  assign (weak1,weak0) bus = 6'b100001;
  assign bus = strong_en ? 6'b110011 : 6'bzzzzzz;
  initial begin
    for (int i = 0; i < 32; ++i) begin
      {strong_en, en, value} = 5'(i);
      #1;
      if (bus !== (strong_en ? 6'b110011 : {2'b10, (en ? value : 3'b000), 1'b1}))
        $fatal(1,"strength drivers %d observed=%b", i, bus);
    end
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
