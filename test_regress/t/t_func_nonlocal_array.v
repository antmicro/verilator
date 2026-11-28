// DESCRIPTION: Verilator: Schedule nonlocal accesses to outlined SystemVerilog functions
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

package model;
  int bank[2];
  int inputs[$] = '{7, 11};
  function automatic int apply(const ref int bias);
    bank[0] = bank[1] + bias;
    return bank[0];
  endfunction
endpackage
module t;
  import model::*;
  int result;
  always_comb result = apply(inputs[0]);
  initial begin
    #1;
    if (result != 7 || bank[0] != 7) $fatal(1,"initial %0d %0d",result,bank[0]);
    for (int i=1;i<=5;i++) begin
      bank[1]=i*3;
      #1;
      if (result != i*3+7 || bank[0] != result)
        $fatal(1,"bank[1]=%0d expected %0d got %0d and %0d",bank[1],i*3+7,result,bank[0]);
    end
    $display("*-* All Finished *-*"); $finish;
  end
endmodule
