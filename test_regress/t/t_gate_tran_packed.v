// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0
module bridge(inout wire a,b);
   tran (a,b);
endmodule
module vector_pad(inout wire [1:0] l, r);
   bridge pads[1:0](l,r);
endmodule
module t;
   tri [3:0] left;
   tri [0:1] right;
   bit drive0, drive1;
   assign left[2] = drive0 ? 1'b1 : 1'bz;
   assign right[1] = drive1 ? 1'b0 : 1'bz;
   vector_pad pad(left[2:1],right);
   initial begin
      drive0=1; drive1=1;
      #1;
      if (right[0] !== 1 || left[1] !== 0 || left[3] !== 1'bz) $fatal;
      drive0=0;
      #1;
      if (right[0] !== 1'bz || left[1] !== 0) $fatal;
      drive1=0;
      #1;
      if (pad.l !== 2'bzz || right !== 2'bzz) $fatal;
      $display("*-* All Finished *-*");
      $finish;
   end
endmodule
