// DESCRIPTION: Verilator: Resolve a member selected through a constant associative array index
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

class entry;
  int value;
endclass

class lookup #(type T = entry);
  T names[string];
  T numbers[bit [95:0]];
endclass

class client extends lookup#(entry);
  function void run();
    string key = "a_key_longer_than_four_bytes";
    names[key] = new;
    names[""] = new;
    names["a_key_longer_than_four_bytes"].value = 7;
    names[""].value = 3;
    if (names.size() != 2 || names[key].value != 7 || names[""].value != 3) $stop;
    numbers[96'h10000000000000002] = new;
    numbers[2] = new;
    numbers[96'h10000000000000002].value = 11;
    numbers[2].value = 19;
    if (numbers.size() != 2 || numbers[96'h10000000000000002].value != 11) $stop;
    if (numbers[2].value != 19) $stop;
  endfunction
endclass

module t;
  initial begin
    client obj;
    obj = new;
    obj.run();
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
