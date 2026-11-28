// DESCRIPTION: Verilator: Nested constraints on distinct classes with the same name
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

package common_pkg;
  class base_item;
    rand byte value;
  endclass
  class owner;
    rand base_item member;
  endclass
endpackage

package item_pkg;
  class transaction extends common_pkg::base_item;
    rand byte derived_value;
    byte selected = 12;
    constraint rule {
      value == selected;
      derived_value == selected + 1;
    }
  endclass
endpackage

module t;
  class transaction extends common_pkg::base_item;
    rand byte derived_value;
    byte selected = 37;
    constraint rule {
      value == selected;
      derived_value == selected + 1;
    }
  endclass

  initial begin
    automatic common_pkg::owner obj = new;
    automatic item_pkg::transaction pkg_item = new;
    automatic transaction local_item = new;

    obj.member = pkg_item;
    if (obj.randomize() != 1 || pkg_item.value != 12 || local_item.value != 0) $stop;
    if (pkg_item.derived_value != 13 || local_item.derived_value != 0) $stop;
    obj.member = local_item;
    if (obj.randomize() != 1 || local_item.value != 37 || pkg_item.value != 12) $stop;

    if (local_item.derived_value != 38 || pkg_item.derived_value != 13) $stop;

    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
