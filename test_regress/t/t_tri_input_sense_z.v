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
module t;
   bit en,val;
   tri p;
   assign p = en ? val : 1'bz;
   wire floating, constant_z, float_open;
   channel ch(p,floating,constant_z,float_open);
   initial begin
      #1;
      if (!floating || constant_z || !float_open) $fatal(1,"initial float");
      en=1;
      #1;
      if (floating || constant_z || !float_open) $fatal(1,"active zero");
      val=1;
      #1;
      if (floating) $fatal(1,"active one");
      en=0;
      #1;
      if (!floating) $fatal(1,"release");
      $display("*-* All Finished *-*");
      $finish;
   end
endmodule
