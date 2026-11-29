// DESCRIPTION: Verilator: Logical and bitwise operations convert a floating value to X
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 Wilson Snyder
// SPDX-License-Identifier: CC0-1.0

module t;
  bit [1:0] mode;
  bit connect_pin;
  wire pin = (mode == 0) ? 1'bz : (mode == 3) ? 1'bx : (mode == 2);
  wire [3:0] bus = {1'b1, pin, pin, 1'b0};
  wire [3:0] or_zero = bus | 4'b0;
  wire [3:0] and_ones = 4'b1111 & bus;
  wire bitwise_value = pin | 1'b0;
  wire logical_value = pin && 1'b1;
  wire gated = connect_pin ? (pin || 1'b0) : 1'bz;
  int calls;

  function automatic bit sample();
    ++calls;
    return connect_pin;
  endfunction

  initial begin
    for (int i = 0; i < 10; ++i) begin
      mode = 2'(i);
      connect_pin = (i >= 4);
      #1;
      if ((pin === 1'bz) != (mode == 0)) $stop;
      if ((gated === 1'bz) == connect_pin) $stop;
      if (bitwise_value === 1'bz || logical_value === 1'bz) $stop;
      if (or_zero === 4'b1zz0 || and_ones === 4'b1zz0) $stop;
      if ((pin | 1'b0) === 1'bz || (1'b0 || pin) === 1'bz) $stop;
      if ((1'b1 & pin) === 1'bz || (pin && 1'b1) === 1'bz) $stop;
      if ((pin | pin) === 1'bz || (pin && pin) === 1'bz) $stop;
      if (mode == 1 && (or_zero !== 4'b1000 || and_ones !== 4'b1000)) $stop;
      if (mode == 2 && (or_zero !== 4'b1110 || and_ones !== 4'b1110)) $stop;
      if ((pin || 1'b1) !== 1'b1 || (pin && 1'b0) !== 1'b0) $stop;
      if (1'bz === (sample() | pin)) $stop;
      if (!(1'bz !== (pin | sample()))) $stop;
      if ((1'b1 || sample()) !== 1'b1 || (1'b0 && sample()) !== 1'b0) $stop;
      if (calls != (i + 1) * 2) $stop;
    end
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
