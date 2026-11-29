// DESCRIPTION: Compare a partially driven alias without retaining its floating payload
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0
module t;
  bit [31:0] stimulus;
  wire [31:0] high_seen, low_seen;
  for (genvar n = 0; n < 32; ++n) begin : lane
    wire [1:0] payload_source, payload_view;
    alias payload_source = payload_view;
    assign payload_source[0] = stimulus[n];
    assign high_seen[n] = payload_view === 2'bz1;
    assign low_seen[n] = payload_view === 2'bz0;
  end
  initial begin
    stimulus = 32'h1ace;
    repeat (256) begin
      stimulus = stimulus * 32'd1664525 + 32'd1013904223;
      #1;
      if (high_seen !== stimulus || low_seen !== ~stimulus) $fatal(1, "incorrect alias payload");
    end
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
