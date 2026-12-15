// DESCRIPTION: Verilator: Verilog Test module
//
// This file ONLY is placed under the Creative Commons Public Domain, for
// any use, without warranty, 2026 by Verilator Authors.
// SPDX-FileCopyrightText: 2026 Wilson Snyder
// SPDX-License-Identifier: CC0-1.0

module t;
  typedef bit [7:0] octet_t;
  typedef octet_t bytes_t[];

  task automatic check_bytes(input bytes_t data, input bit [31:0] expected);
    if (data.size() != 4) $stop;
    foreach (data[i]) begin
      if (data[i] != expected[31 - i * 8 -: 8]) $stop;
    end
  endtask

  function automatic bit check_queue(input bit [15:0] words[$]);
    return words.size() == 2 && words[0] == 16'h1234 && words[1] == 16'h5678;
  endfunction

  initial begin
    bit [31:0] value;
    value = 32'h12345678;
    check_bytes({<<8{value}}, 32'h78563412);
    check_bytes({>>{value}}, 32'h12345678);
    check_bytes({<<8{{<<16{value}}}}, 32'h34127856);
    if (!check_queue({>>{value}})) $stop;
    $write("*-* All Finished *-*\n");
    $finish;
  end
endmodule
