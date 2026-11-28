// DESCRIPTION: Verilator: Schedule nonlocal accesses to outlined SystemVerilog functions
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

package model;
  typedef struct packed {logic [15:0] read_part, write_part;} Pair;
  typedef struct {int src, dst;} Fields;
  Pair packed_bank;
  Fields unpacked_bank;
  int bias[$] = '{4, 9};
  function automatic int packed_op(const ref int addend);
    packed_bank.write_part = packed_bank.read_part + 16'(addend);
    return int'(packed_bank.write_part);
  endfunction
  function automatic int struct_op(const ref int addend);
    unpacked_bank.dst = unpacked_bank.src + addend;
    return unpacked_bank.dst;
  endfunction
  function automatic int inner(const ref int addend);
    return packed_op(addend);
  endfunction
endpackage
module t;
  import model::*;
  bit clock;
  int next_value, p_result, s_result;
  always_ff @(posedge clock) begin
    packed_bank.read_part <= 16'(next_value);
  end
  always @(posedge clock) unpacked_bank.src = 2 * next_value;
  always_comb p_result = inner(bias[0]);
  always_comb s_result = struct_op(bias[1]);
  initial begin
    for (int i=0;i<8;i++) begin
      next_value=11*i+5;
      #1 clock=1;
      #1;
      if(p_result!=next_value+4 || s_result!=2*next_value+9)
        $fatal(1,"NBA %0d: expected %0d,%0d observed %0d,%0d",i,next_value+4,2*next_value+9,p_result,s_result);
      clock=0;
    end
    $display("*-* All Finished *-*"); $finish;
  end
endmodule
