// DESCRIPTION: Verilator: C layout of packed elements in unpacked DPI open arrays
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

module t;
  import "DPI-C" function int check_scalar(input bit a[]);
  import "DPI-C" function int check_bytes(input byte unsigned a[]);
  import "DPI-C" function int check_one(input bit [0:0] a[]);
  import "DPI-C" function int check_octets(input bit [7:0] a[]);
  import "DPI-C" function int check_matrix(input bit [3:0][1:0] a[]);
  import "DPI-C" function int check_shorts(input bit [15:0] a[]);
  import "DPI-C" function int check_mid(input bit [16:0] a[]);
  import "DPI-C" function int check_words(input bit [31:0] a[]);
  import "DPI-C" function int check_quads(input bit [63:0] a[]);
  import "DPI-C" function int check_wide(input bit [71:0] a[]);

  initial begin
    localparam bit [95:0] Value = 96'hfedcba98_76543210_89abcd00;
    bit scalar[8];
    byte unsigned bytes[8];
    bit [0:0] one[8];
    bit [7:0] octets[];
    bit [3:0][1:0] matrix[8];
    bit [15:0] shorts[8];
    bit [16:0] mid[8];
    bit [31:0] words[8];
    bit [63:0] quads[8];
    bit [71:0] wide[8];
    octets = new[8];
    for (int i = 0; i < 8; ++i) begin
      scalar[i] = 1'(Value + 96'(i));
      bytes[i] = 8'(Value + 96'(i));
      one[i] = 1'(Value + 96'(i));
      octets[i] = 8'(Value + 96'(i));
      matrix[i] = 8'(Value + 96'(i));
      shorts[i] = 16'(Value + 96'(i));
      mid[i] = 17'(Value + 96'(i));
      words[i] = 32'(Value + 96'(i));
      quads[i] = 64'(Value + 96'(i));
      wide[i] = 72'(Value + 96'(i));
    end
    if (check_scalar(scalar) != 0) $stop;
    if (check_bytes(bytes) != 0) $stop;
    if (check_octets(octets) != 0) $stop;
    if (check_one(one) != 0) $stop;
    if (check_matrix(matrix) != 0) $stop;
    if (check_shorts(shorts) != 0) $stop;
    if (check_mid(mid) != 0) $stop;
    if (check_words(words) != 0) $stop;
    if (check_quads(quads) != 0) $stop;
    if (check_wide(wide) != 0) $stop;
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
