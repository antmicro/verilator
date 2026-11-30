// DESCRIPTION: Verilator: Logical equality of partly driven packed nets in an if
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

module pad_reader(inout wire [1:0] a, b);
   task automatic check(input bit match, mismatch);
      bit eq, neq, not_eq, not_neq;
      {eq, neq, not_eq, not_neq} = 0;
      if (a == b) eq = 1;
      if (a != b) neq = 1;
      if (!(a == b)) not_eq = 1;
      if (!(a != b)) not_neq = 1;
      if ({eq, neq, not_eq, not_neq} !== {match, mismatch, mismatch, match}) $stop;
   endtask
endmodule

module t;
   bit [1:0] a_data, a_enable, b_data, b_enable;
   tri [1:0] a, b;
   for (genvar i = 0; i < 2; ++i) begin
      assign a[i] = a_enable[i] ? a_data[i] : 1'bz;
      assign b[i] = b_enable[i] ? b_data[i] : 1'bz;
   end
   pad_reader reader(a, b);

   initial begin
      // Each base-three digit selects driven zero, driven one, or floating.
      for (int l = 0; l < 9; ++l) begin
         for (int r = 0; r < 9; ++r) begin
            bit different;
            a_data = {(l / 3) == 1, (l % 3) == 1};
            a_enable = {(l / 3) != 2, (l % 3) != 2};
            b_data = {(r / 3) == 1, (r % 3) == 1};
            b_enable = {(r / 3) != 2, (r % 3) != 2};
            #1;
            different = |((a_data ^ b_data) & a_enable & b_enable);
            reader.check((&(a_enable & b_enable)) && !different, different);
         end
      end
      $display("*-* All Finished *-*");
      $finish;
   end
endmodule
