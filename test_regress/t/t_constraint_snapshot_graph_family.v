// DESCRIPTION: Verilator: Snapshot shared children across a mixed class hierarchy
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

module t;
  class Leaf;
    rand bit [7:0] value;
    constraint limits {value inside {[2:20]};}
  endclass
  class OtherLeaf extends Leaf;
    rand int extra;
    constraint pick {extra==int'(value)+1;}
  endclass
  class Branch;
    rand int id;
    constraint base {id==13;}
  endclass
  class Fork extends Branch;
    rand Leaf members[$];
  endclass
  class Twig extends Branch;
    rand byte data;
    constraint leaf_rule {data==11;}
  endclass
  class Tree;
    rand Branch nodes[$];
  endclass
  initial begin
    automatic Leaf one=new;
    automatic OtherLeaf two=new;
    automatic Fork forked=new;
    automatic Twig twig=new;
    automatic Tree tree=new;
    int a,b,id;
    if(two.randomize()!=1 || two.extra!=int'(two.value)+1) $fatal(1,"standalone scalar");
    if(twig.randomize()!=1 || twig.data!=11) $fatal(1,"sibling leaf");
    forked.members={one,two,one,null}; tree.nodes={forked,twig,forked,null};
    if(tree.randomize()!=1 || forked.id!=13 || twig.data!=11 || two.extra!=int'(two.value)+1
       || !(one.value inside {[2:20]})) $fatal(1,"graph");
    a=int'(one.value); b=int'(two.value); id=twig.id;
    if(tree.randomize() with {nodes[0].id==17;}!=0 || one.value!=8'(a) || two.value!=8'(b)
       || twig.id!=id || tree.nodes[0]!=tree.nodes[2] || forked.members[0]!=forked.members[2])
      $fatal(1,"graph rollback");
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
