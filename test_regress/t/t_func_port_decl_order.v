// DESCRIPTION: Verilator: Later formal does not shadow preceding function ranges
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

module t;
  localparam int Width = 3;
  function automatic bit [Width:0] select_arg;
    input bit [Width-1:0] value;
    input int Width;
    return (Width == 9) ? {1'b0, value} : '0;
  endfunction
  int value = 7;

  function automatic int probe();
    int result;
    begin : enclosing
      bit [Width-1:0] from_module;
      localparam int Width = 2;
      int early = value;
      int value = 11;
      begin : nested
        bit [Width-1:0] from_enclosing;
        localparam int Width = 1;
        int captured = value;
        int value = 13;
        if ($bits(from_module) != 3 || $bits(from_enclosing) != 2 ||
            early != 7 || captured != 11 || Width != 1 || value != 13)
          $fatal(1,"widths %0d %0d values %0d %0d", $bits(from_module), $bits(from_enclosing), early, captured);
        result = Width + value;
      end
    end
    return result;
  endfunction

  initial begin
    if (probe() != 14) $fatal;
    if (select_arg(3'd7, 9) != 4'd7 || $bits(select_arg(0, 0)) != 4) $fatal;
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
