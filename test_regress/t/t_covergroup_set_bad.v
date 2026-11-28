// DESCRIPTION: Verilator: Reject associative arrays, incompatible elements and a scalar as coverpoint bin sets
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

module t;
  typedef int map_t[int];
  class entry;
  endclass
  typedef entry handles_t[$];

  covergroup cg(input map_t map, input handles_t handles, input bit scalar)
      with function sample(int x);
    cp: coverpoint x {
      bins not_a_set[] = map;
      bins not_values[] = handles;
      bins scalar_set[] = scalar;
    }
  endgroup
endmodule
