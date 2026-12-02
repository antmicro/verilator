// DESCRIPTION: Verilator: Read a module net's current drive state inside a subroutine
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 Wilson Snyder
// SPDX-License-Identifier: CC0-1.0

module source(input bit en, value);
  wire pin = en ? value : 1'bz;
endmodule

module t;
  bit en, value;
  wire logic pin = en ? value : 1'bz;
  wire [64:0] bus = {pin, 63'b0, pin};
  source child(en, value);
  bit sampled_bit;
  logic observed;
  int calls;

  function automatic bit sample();
    ++calls;
    return 0;
  endfunction

  function automatic bit floating();
    return pin === 1'bz;
  endfunction

  task automatic check(input bit released);
    if (floating() != released) $stop;
    if ((1'bz !== pin) == released) $stop;
    if ((bus === {1'bz, 63'b0, 1'bz}) != released) $stop;
    if ((child.pin === 1'bz) != released) $stop;
    if ((bus[released ? 64 : 0] === 1'bz) != released) $stop;
    if (({bus[64], released} === 2'bz1) != released) $stop;
    if (({bus[64], bus[0]} === 2'bzz) != released) $stop;
    if ((pin | value) === 1'bz || (pin || value) === 1'bz) $stop;
    if ((sample() | pin) === 1'bz) $stop;
    sampled_bit = pin;
    if (sampled_bit === 1'bz) $stop;
    if (sampled_bit != (released ? 1'b0 : value)) $stop;
    observed = pin === 1'bz;
    if (observed != released) $stop;
  endtask

  task automatic retain(input bit released);
    logic [2:0] saved;
    logic [2:0] copied;
    bit [2:0] converted;
    saved = {pin, value, child.pin};
    copied = saved;
    converted = saved;
    #2;
    if (released) begin
      if (copied !== 3'bz1z || converted !== 3'b010) $stop;
      copied[1] = pin;
      if (copied !== 3'bz0z) $stop;
      // The condition observes the stored value before this assignment overwrites it.
      copied = (copied === 3'bz0z) ? 3'b101 : 3'b010;
      if (copied !== 3'b101) $stop;
    end else begin
      if (copied !== 3'b111 || converted !== 3'b111) $stop;
    end
  endtask

  task automatic change_drive();
    check(0);
    en = 0;
    #1;
    check(1);
    // Another process drives a zero while this task is suspended.
    #2;
    check(0);
  endtask

  initial begin
    en = 1;
    value = 1;
    #1;
    fork
      begin
        #1;
        change_drive();
      end
      retain(0);
      begin
        #2;
        retain(1);
      end
    join
    if (calls != 3) $stop;
    $display("*-* All Finished *-*");
    $finish;
  end
  initial begin
    #4;
    value = 0;
    en = 1;
  end
endmodule
