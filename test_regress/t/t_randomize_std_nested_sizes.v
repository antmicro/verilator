// DESCRIPTION: Verilator: Scope-randomized multidimensional array shapes
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

module t;
  bit [7:0] rows[][][];
  bit [7:0] bounded[2][$:3];
  initial begin
    automatic bit [7:0] saved[][][];
    for (int n=1; n<=3; ++n) begin
      if (std::randomize(rows) with {
        rows.size()==n;
        foreach(rows[i]) rows[i].size()==i+1;
        foreach(rows[i,j]) rows[i][j].size()==j+2;
        foreach(rows[i,j,k]) rows[i][j][k]==8'(i+j+k+n);
      } != 1) $fatal(1,"scope solve for n=%0d",n);
      if (rows.size()!=n || rows[n-1].size()!=n || rows[n-1][n-1].size()!=n+1
          || rows[n-1][n-1][n] != 8'(4*n-2)) $fatal(1,"scope shape for n=%0d",n);
    end
    saved=rows;
    if (std::randomize(rows) with {
      rows.size()==2;
      foreach (rows[i]) rows[i].size()==1;
      foreach (rows[i,j]) {
        rows[i][j].size()==2;
        rows[i][j].size()==3;
      }
    } != 0 || rows != saved) $fatal(1,"failed scope solve modified an argument");
    for (int n=1; n<=3; ++n) begin
      if (std::randomize(bounded) with {
        foreach(bounded[i]) bounded[i].size()==n+i;
        foreach(bounded[i,j]) bounded[i][j]==8'(i+j+n);
      } != 1 || bounded[0].size()!=n || bounded[1].size()!=n+1
          || bounded[1][n]!=8'(1+n+n)) $fatal(1,"fixed outer and bounded inner %0d",n);
    end
    if (std::randomize(bounded) with {bounded[0].size()==5;} != 0 ||
        bounded[0].size()!=3 || bounded[1].size()!=4) $fatal(1,"bounded rollback");
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
