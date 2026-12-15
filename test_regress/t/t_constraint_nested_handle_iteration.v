// DESCRIPTION: Verilator: Register fields in the loop that selects the object
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

module t;
  class Node;
    rand Node links[];
    rand bit [7:0] value;
    byte unsigned target;
    constraint successors {
      foreach (links[i])
        if (links[i] != null) links[i].value == target;
    }
  endclass
  initial begin
    automatic Node a=new, b=new, c=new, d=new, spare=new;
    a.links='{null,b,c,b};
    b.links='{d,null,d};
    c.links='{spare};
    for (int step=0; step<6; step++) begin
      a.target=8'(9+step); b.target=8'(33+step); c.target=8'(73+step);
      if (a.randomize()!=1 || b.value!=a.target || c.value!=a.target
          || d.value!=b.target || spare.value!=c.target)
        $fatal(1,"nested iteration %0d",step);
      b.links='{null,spare};
      c.links='{d,d};
      if (a.randomize()!=1 || d.value!=c.target || spare.value!=b.target)
        $fatal(1,"replaced links %0d",step);
      b.links='{d,null,d}; c.links='{spare};
    end
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
