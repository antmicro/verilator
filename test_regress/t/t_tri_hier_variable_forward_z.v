// DESCRIPTION: Verilator: Forward a released bit through generated variables
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

module t;
  bit release_driver;
  logic [1:0] source;
  assign source = release_driver ? 2'bz0 : 2'b10;
  for (genvar n = 0; n < 3; n++) begin : chain
    logic [1:0] value;
    if (n == 0) assign value = source;
    else assign value = {chain[n-1].value[1], chain[n-1].value[0]};
  end
  wire [1:0] observed = chain[2].value;
  initial begin
    #1;
    if (observed !== 2'b10) $fatal(1, "initial drive");
    release_driver = 1;
    #1;
    if (observed !== 2'bz0 || observed[1] !== 1'bz || observed[0] !== 1'b0) $fatal(1, "released high bit");
    release_driver = 0;
    #1;
    if (observed !== 2'b10) $fatal(1, "restored drive");
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
