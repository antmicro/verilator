// DESCRIPTION: Verilator: Solve nested dynamic dimensions and restore failed resizes
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

module t;
  class Matrix;
    rand bit [7:0] data[1:0][][][$:5];
    int step;
    bit impossible;
    constraint dimensions {
      foreach (data[i]) data[i].size() == 1 + (step+i)%2;
      foreach (data[i,j]) data[i][j].size() == 1 + (step+i+j)%3;
      foreach (data[i,j,k]) {
        if (impossible && i==0 && j==0 && k==0) data[i][j][k].size()==7;
        else data[i][j][k].size() == (step+i+j+k)%5;
      }
    }
    constraint values {
      foreach (data[i,j,k,l]) data[i][j][k][l] == 8'(10*i+7*j+4*k+l+step);
    }
    function bit has_shape(int n);
      foreach (data[i]) if (data[i].size()!=1+(n+i)%2) return 0;
      foreach (data[i,j]) if (data[i][j].size()!=1+(n+i+j)%3) return 0;
      foreach (data[i,j,k]) if (data[i][j][k].size()!=(n+i+j+k)%5) return 0;
      foreach (data[i,j,k,l]) if (data[i][j][k][l]!=8'(10*i+7*j+4*k+l+n)) return 0;
      return 1;
    endfunction
  endclass
  class InlineShape;
    rand bit [7:0] data[][][];
  endclass
  class CoupledShape;
    rand bit [7:0] data[][][][$:3];
    int demand;
    constraint dimensions {
      data.size() inside {[1:4]};
      foreach (data[i]) data[i].size() == data.size();
      data[0].size() == 2;
      foreach (data[i,j]) data[i][j].size() inside {[1:4]};
      foreach (data[i,j,k]) data[i][j][k].size() == data[i][j].size();
      data[0][0][0].size() == demand;
    }
    constraint values {
      foreach (data[i,j,k,l]) data[i][j][k][l] == 8'(i+j+k+l);
    }
  endclass
  initial begin
    automatic Matrix m = new;
    automatic InlineShape q = new;
    automatic CoupledShape c = new;
    automatic bit [7:0] bounded[][$:1];
    if (std::randomize(bounded) with {
      bounded.size() inside {[0:4]};
      foreach (bounded[i]) bounded[i].size() == bounded.size();
      bounded[1].size() == 2;
      foreach (bounded[i,j]) bounded[i][j] == 8'(4*i+j);
    } != 1 || bounded.size()!=2 || bounded[1].size()!=2 || bounded[1][1]!=5) $stop;
    for (int n=4; n>=1; --n) begin
      c.demand=n;
      if (c.randomize()!=1 || c.data.size()!=2 || c.data[0].size()!=2
          || c.data[0][0].size()!=n) $fatal(1,"coupled shape %0d",n);
      foreach (c.data[i,j,k])
        if (c.data[i][j][k].size()!=c.data[i][j].size()) $stop;
      foreach (c.data[i,j,k,l]) if (c.data[i][j][k][l]!=8'(i+j+k+l)) $stop;
    end
    if (q.randomize() with {
      data.size()==2;
      foreach (data[i]) data[i].size()==i+1;
      foreach (data[i,j]) data[i][j].size()==i+j+1;
      foreach (data[i,j,k]) data[i][j][k]==8'(i+j+k);
    } != 1) $stop;
    if (q.data.size()!=2 || q.data[1].size()!=2 || q.data[1][1].size()!=3
        || q.data[1][1][2]!=4) $stop;
    for (int step=0; step<8; step++) begin
      m.step=step;
      if (m.randomize()!=1 || !m.has_shape(step)) $fatal(1,"shape %0d",step);
      m.step=step+1;
      m.impossible=1;
      if (m.randomize()!=0 || !m.has_shape(step)) $fatal(1,"bounded failure rollback %0d",step);
      m.impossible=0;
      m.data.rand_mode(0);
      if (m.randomize()!=0 || !m.has_shape(step)) $fatal(1,"frozen %0d",step);
      m.data.rand_mode(1);
    end
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
