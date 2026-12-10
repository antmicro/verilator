// DESCRIPTION: Verilator: Verilog Test module
//
// This file ONLY is placed under the Creative Commons Public Domain, for
// any use, without warranty, 2026 by Verilator Authors.
// SPDX-FileCopyrightText: 2026 Wilson Snyder
// SPDX-License-Identifier: CC0-1.0

// verilog_format: off
`define stop $stop
`define checkh(gotv, expv) do if ((gotv) !== (expv)) begin $write("%%Error: %s:%0d:  got='h%x exp='h%x\n", `__FILE__,`__LINE__, (gotv), (expv)); `stop; end while(0);
// verilog_format: on

module t;
  bit source_bits[];
  int unsigned destination_words[];

  initial begin
    source_bits = new[37];
    source_bits[0] = 1;
    source_bits[2] = 1;
    source_bits[5] = 1;
    source_bits[31] = 1;
    source_bits[36] = 1;

    destination_words = {>>{source_bits}};
    `checkh(destination_words.size(), 2);
    `checkh(destination_words[0], 32'ha4000001);
    `checkh(destination_words[1], 32'h08000000);

    destination_words = {<<{source_bits}};
    `checkh(destination_words.size(), 2);
    `checkh(destination_words[0], 32'h84000001);
    `checkh(destination_words[1], 32'h28000000);

    begin
      // Queue streamed into dynamic arrays
      typedef byte byte_array_t[];
      byte source_q[$];
      byte_array_t destination_bytes;
      logic [11:0] destination_12[];
      logic [3:0] destination_4[];
      source_q = '{8'h12, 8'h34, 8'h56};
      destination_bytes = {>>{source_q}};
      `checkh(destination_bytes.size(), 3);
      `checkh(destination_bytes[0], 8'h12);
      `checkh(destination_bytes[2], 8'h56);
      destination_bytes = {<<8{source_q}};
      `checkh(destination_bytes.size(), 3);
      `checkh(destination_bytes[0], 8'h56);
      `checkh(destination_bytes[2], 8'h12);
      destination_12 = {>>{source_q}};
      `checkh(destination_12.size(), 2);
      `checkh(destination_12[0], 12'h123);
      `checkh(destination_12[1], 12'h456);
      destination_4 = {>>{source_q}};
      `checkh(destination_4.size(), 6);
      foreach (destination_4[i]) `checkh(destination_4[i], 4'(i + 1));
      destination_4 = {<<4{source_q}};
      `checkh(destination_4.size(), 6);
      foreach (destination_4[i]) `checkh(destination_4[i], 4'(6 - i));
      destination_words = {<<4{source_q}};
      `checkh(destination_words.size(), 1);
      `checkh(destination_words[0], 32'h65432100);
    end

    begin
      bit [31:0] ascending[2];
      bit [31:0] descending[2:1];
      bit [7:0] bytes[$];
      bit [63:0] stream;
      ascending = '{32'h12345678, 32'h9abcdef0};
      descending = ascending;

      bytes = {<<32{ascending}};
      stream = {>>{bytes}};
      `checkh(bytes.size(), 8);
      `checkh(stream, 64'h9abcdef0_12345678);

      bytes = {<<8{ascending}};
      stream = {>>{bytes}};
      `checkh(stream, 64'hf0debc9a_78563412);

      bytes = {<<12{descending}};
      stream = {>>{bytes}};
      `checkh(stream, 64'hef0bcd89_a5672341);

      {>>{bytes}} = descending;
      stream = {>>{bytes}};
      `checkh(stream, 64'h12345678_9abcdef0);
    end

    begin
      int unsigned words[$];
      bit [63:0] hi;
      bit [127:0] mid, lo;
      for (int i = 0; i < 10; ++i) words.push_back(i);

      {hi, mid, lo} = {<<32{words}};
      `checkh(hi, {32'd9, 32'd8});
      `checkh(mid, {32'd7, 32'd6, 32'd5, 32'd4});
      `checkh(lo, {32'd3, 32'd2, 32'd1, 32'd0});
      {hi, mid, lo} = {>>{words}};
      `checkh(hi, {32'd0, 32'd1});
      `checkh(mid, {32'd2, 32'd3, 32'd4, 32'd5});
      `checkh(lo, {32'd6, 32'd7, 32'd8, 32'd9});
    end

    begin
      byte unsigned source_bytes[];
      bit [31:0] words[3];
      bit [31:0] descending[2:0];
      source_bytes = '{8'h12, 8'h34, 8'h56, 8'h78, 8'h9a, 8'hbc};
      words = {>>byte{source_bytes}};
      `checkh(words[0], 32'h12345678);
      `checkh(words[1], 32'h9abc0000);
      `checkh(words[2], 0);
      descending = {<<byte{source_bytes}};
      `checkh(descending[2], 32'hbc9a7856);
      `checkh(descending[1], 32'h34120000);
      `checkh(descending[0], 0);
      source_bytes.delete();
      words = {>>byte{source_bytes}};
      foreach (words[i]) `checkh(words[i], 0);
    end

    $write("*-* All Finished *-*\n");
    $finish;
  end
endmodule
