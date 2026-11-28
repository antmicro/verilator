// DESCRIPTION: Verilator: Resolve state handles to the randomized object
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

module t;
  typedef class Owner;
  class Rule;
    Owner a,b,c,d;
    int total, count, selected;
    constraint preferences {
      soft a.value inside {[0:15]};
      disable soft b.value;
      solve a.value before a.secondary;
      unique {c.value, c.secondary};
    }
    constraint sum {
      int'(a.value)+int'(b.value)+int'(c.value)+int'(d.value) == total;
      a.q.size()+b.q.size()+c.q.size()+d.q.size() == count;
      a.q[int'(b.value[0])] + d.q[int'(c.value[0])] == selected;
      foreach (c.q[k]) c.q[k] inside {[1:15]};
    }
  endclass
  class Owner;
    rand Rule rules[$];
    rand bit [3:0] value, secondary;
    rand int q[$:3];
    constraint shape {secondary==2; value==5; q.size()==2; q[0]==4; q[1]==7;}
  endclass
  initial begin
    automatic Owner root=new, ext=new;
    automatic Rule r=new;
    root.rules={r}; ext.value=10; ext.q='{8,9,10};
    for (int mask=0;mask<16;mask++) begin
      automatic int roots=$countones(mask);
      r.a=mask[0]?root:ext; r.b=mask[1]?root:ext;
      r.c=mask[2]?root:ext; r.d=mask[3]?root:ext;
      r.total=roots*5+(4-roots)*10;
      r.count=roots*2+(4-roots)*3;
      r.selected=(mask[0]?(mask[1]?7:4):(mask[1]?9:8))+
                 (mask[3]?(mask[2]?7:4):(mask[2]?9:8));
      if(root.randomize()!=1 || root.value!=5 || root.q!='{4,7}) $fatal(1,"mask %d",mask);
      ++r.total;
      if(root.randomize()!=0 || root.value!=5 || root.q!='{4,7}
         || ext.value!=10 || ext.q!='{8,9,10}) $fatal(1,"rollback %d",mask);
    end
    $display("PASS sixteen alias combinations and contradictory solves");
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
