// DESCRIPTION: Verilator: Verilog Test module
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2020 Wilson Snyder
// SPDX-License-Identifier: CC0-1.0

module t;

  integer a[];
  typedef logic [12:0] pair_t [2];
  pair_t pairs[];
  bit [6:0] q[$];

  initial begin
    if ($bits(a) != 0) $stop;
    a = new[10];
    if ($bits(a) != 10 * 32) $stop;
    a.delete();
    if ($bits(a) != 0) $stop;
    pairs = new[3];
    if ($bits(pairs) != 3 * 2 * 13) $stop;
    if ($bits(q) != 0) $stop;
    q.push_back('1);
    q.push_back('0);
    if ($bits(q) != 14) $stop;
    void'(q.pop_front());
    if ($bits(q) != 7) $stop;
    $write("*-* All Finished *-*\n");
    $finish;
  end

endmodule
