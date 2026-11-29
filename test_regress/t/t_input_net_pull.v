// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0
module pad(inout wire pin, input bit en);
   assign pin = en ? 1'b0 : 1'bz;
endmodule
module wrapper(input wire pin, input bit en, output wire seen);
   pad p(pin, en);
   assign seen = pin;
endmodule
module t;
   tri1 pull_up;
   bit en;
   wire seen;
   wrapper w(pull_up, en, seen);
   initial begin
      #1;
      if (pull_up !== 1 || seen !== 1) $fatal(1, "idle pull-up");
      en = 1;
      #1;
      if (pull_up !== 0 || seen !== 0) $fatal(1, "child drives low");
      en = 0;
      #1;
      if (pull_up !== 1 || seen !== 1) $fatal(1, "pull-up after release");
      $display("*-* All Finished *-*");
      $finish;
   end
endmodule
