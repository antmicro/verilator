// DESCRIPTION: Verilator: Preserve narrow reference arguments in outlined calls
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

class lookup;
  int total;
  function void apply(input int amount, input bit [5:0] command, input bit [12:0] mask,
                      ref bit [5:0] result);
    if (command != 0) begin
      total = amount;
      total += int'(command) * amount;
      total ^= int'(mask);
      $display("a=%0d", total);
      total += amount + int'(command);
      $display("b=%0d", total);
      total += amount * int'(command) + int'(mask);
      result = result + command;
      $display("c=%0d", total);
    end
  endfunction
  function void single(input bit [5:0] command);
    if (command != 0) begin
      total += int'(command);
      $display("d=%0d", total);
      total += int'(command);
      $display("e=%0d", total);
      total += int'(command);
    end
  endfunction
endclass

module t;
  initial begin
    lookup obj;
    bit [5:0] result;
    obj = new;
    result = 6'd60;
    obj.apply(3, 6'd17, 13'd612, result);
    if (obj.total !== 1277) $stop;
    if (result !== 6'd13) $stop;
    obj.single(6'd21);
    if (obj.total !== 1340) $stop;
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
