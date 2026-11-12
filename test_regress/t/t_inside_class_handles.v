// DESCRIPTION: Verilator: Membership of a base handle in containers of derived handles
// SPDX-FileCopyrightText: 2026 Wilson Snyder
// SPDX-License-Identifier: CC0-1.0

class Base; endclass
class Child extends Base; endclass
module t;
  initial begin
    Child member;
    Child others[2];
    Child q[$];
    Child assoc[int];
    Base obj;
    member = new;
    obj = member;
    others[0] = member;
    q.push_back(member);
    assoc[9] = member;
    if (!(obj inside {others}) || !(obj inside {q}) || !(obj inside {assoc})) $stop;
    obj = new;
    if (obj inside {others} || obj inside {q} || obj inside {assoc}) $stop;
    obj = null;
    if (!(obj inside {others}) || obj inside {q} || obj inside {assoc}) $stop;
    $write("*-* All Finished *-*\n");
    $finish;
  end
endmodule
