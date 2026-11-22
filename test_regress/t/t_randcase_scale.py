#!/usr/bin/env python3
# DESCRIPTION: Verilator: Verilog Test driver/expect definition
#
# This program is free software; you can redistribute it and/or modify it
# under the terms of either the GNU Lesser General Public License Version 3
# or the Perl Artistic License Version 2.0.
# SPDX-FileCopyrightText: 2026 Wilson Snyder
# SPDX-License-Identifier: LGPL-3.0-only OR Artistic-2.0

import vltest_bootstrap

test.scenarios('vlt')

test.top_filename = test.obj_dir + "/" + test.name + ".v"


def addition_nodes(arms):
    with open(test.top_filename, "w", encoding="utf-8") as src:
        src.write(
            f"module t(input bit clk, input int unsigned weights[{arms}], output int choice);\n")
        src.write("  always @(posedge clk) randcase\n")
        for i in range(arms):
            src.write(f"    weights[{i}]: choice <= {i};\n")
        src.write("  endcase\nendmodule\n")
    test.compile(verilator_flags2=['--stats', '--no-skip-identical'],
                 make_main=False,
                 verilator_make_gmake=False)
    test.file_cache_clear()
    counts = test.file_grep(test.stats, r'Node count, ADD +([\d ]+)')[0]
    return max(int(count) for count in counts.split())


small = addition_nodes(64)
large = addition_nodes(256)
# Sharing each partial sum keeps the number of additions linear in the number of arms.
if large > 6 * small:
    test.error(f"randcase addition count grew from {small} to {large}")

test.passes()
