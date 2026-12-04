// DESCRIPTION: Verilator: Retain static edges observed while arming a procedural wait
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

module t;
  localparam int N = 129;
  bit [N-1:0] clk;
  int rises[N], falls[N];
  for (genvar i=0; i<N; ++i) begin
    always @(posedge clk[i]) ++rises[i];
    initial begin
      #1;
      clk[i] = 1;
      @(negedge clk[i]);
      ++falls[i];
    end
  end
  initial begin
    #2;
    clk = 0;
    #1;
    for (int i=0; i<N; ++i)
      if (rises[i] != 1 || falls[i] != 1)
        $fatal(1,"lane %0d rises %0d falls %0d", i,rises[i],falls[i]);
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
