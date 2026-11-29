// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0
module wrap(output wire observed);
   tri1 pin;
   assign observed=pin;
endmodule
module t;
   wire observed;
   wrap target(observed);
   class settings;
      bit level;
   endclass
   settings cfg;
   bit active;
   assign target.pin = active ? 1'b0 : 1'bz;
   pullup(target.pin);
   initial begin
      cfg=new;
      #1;
      if (observed !== 1'b1) $fatal(1,"idle");
      cfg.level=1;
      active=cfg.level;
      #1;
      if (observed !== 1'b0) $fatal(1,"drive");
      active=0;
      #1;
      if (observed !== 1'b1) $fatal(1,"release");
      $display("*-* All Finished *-*"); $finish;
   end
endmodule
