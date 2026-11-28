// DESCRIPTION: Verilator: Resolve state handles to the randomized object
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

module t;
  typedef class Owner;
  class Table;
    Owner slots[2];
  endclass
  class Rule;
    Table lookup;
    Owner direct[2];
    int i, j, wanted, length;
    constraint bind_values {
      lookup.slots[i].value + direct[j].value == wanted;
      lookup.slots[i].q.size() + direct[j].q.size() == length;
    }
  endclass
  class Owner;
    rand Rule rules[$];
    rand int value;
    rand int q[$:15];
    constraint contents {value inside {[0:30]}; foreach(q[i]) q[i] == 10+i;}
  endclass
  initial begin
    automatic Owner root = new, other = new;
    automatic Rule r = new;
    r.lookup=new; r.lookup.slots='{root,other}; r.direct='{other,root};
    root.rules={r}; other.value=4; other.q='{17,23,71};
    for(int phase=0;phase<5;phase++) begin
      case (phase)
        0: begin r.i=0; r.j=1; r.wanted=14; r.length=4; end
        1: begin r.i=0; r.j=0; r.wanted=10; r.length=7; end
        2: begin r.i=1; r.j=1; r.wanted=13; r.length=4; end
        3: begin r.i=1; r.j=0; r.wanted=8; r.length=6; end
        4: begin r.i=0; r.j=1; r.wanted=5; r.length=3; end
      endcase
      if (root.randomize()!=int'(phase<4)) $fatal(1,"phase %0d return",phase);
      if (phase<3 && (root.value!=(phase==0?7:phase==1?6:9)
          || root.q.size()!=(phase==0?2:phase==1?4:1))) $fatal(1,"phase %0d shape/value",phase);
      if (phase>=3 && root.q.size()!=1) $fatal(1,"shape after inactive or failed solve");
      if (other.value!=4 || other.q!='{17,23,71}) $fatal(1,"external state changed");
    end
    $display("PASS indexed links through a state object and a state array");
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
