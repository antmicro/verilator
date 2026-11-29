// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0
module t;
  tri a,b,c;
  bit drive_a, drive_b;
  tranif0 connected(a,b,1'b0);
  tranif0 disconnected(b,c,1'b1);
  assign a = drive_a ? 1'b1 : 1'bz;
  assign b = drive_b ? 1'b0 : 1'bz;
  initial begin
    drive_a=1;
    #1;
    if (b!==1 || c!==1'bz) $fatal;
    drive_a=0; drive_b=1;
    #1;
    if (a!==0 || c!==1'bz) $fatal;
    drive_b=0;
    #1;
    if (a!==1'bz || b!==1'bz) $fatal;
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
