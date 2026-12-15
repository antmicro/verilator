#!/usr/bin/env python3
# DESCRIPTION: Verilator: Verilog Test driver/expect definition
#
# This program is free software; you can redistribute it and/or modify it
# under the terms of either the GNU Lesser General Public License Version 3
# or the Perl Artistic License Version 2.0.
# SPDX-FileCopyrightText: 2026 Wilson Snyder
# SPDX-License-Identifier: LGPL-3.0-only OR Artistic-2.0

import re

import vltest_bootstrap

test.scenarios("vlt")
test.top_filename = test.obj_dir + "/t_scheduling_virt_iface_order.v"

# Use distinct interface types so allocating them in a different order can affect trigger IDs.
count = 24
with open(test.top_filename, "w", encoding="utf8") as fh:
    for i in range(count):
        fh.write(f"interface channel{i}; bit value; endinterface\n")
    fh.write("module t;\n")
    for i in range(count):
        fh.write(f"  channel{i} bus{i}(); virtual channel{i} port{i};\n")
    fh.write("  wire observed = " + " & ".join(f"bus{i}.value" for i in range(count)) + ";\n")
    fh.write("  initial begin\n    #1;\n")
    for i in range(count):
        fh.write(f"    port{i} = bus{i}; port{i}.value = 1;\n")
    fh.write("    #1; if (!observed) $stop;\n")
    fh.write('    $display("*-* All Finished *-*");\n    $finish;\n  end\nendmodule\n')

test.compile(verilator_flags2=["--binary", "--no-skip-identical"])
test.execute()

# Trigger numbering must follow scope traversal, independent of pointer values.
header = test.file_contents(test.obj_dir + "/" + test.vm_prefix + "___024root.h")
order = re.findall(r'__Vtrigprevvif_ico_\w*__DOT__bus(\d+)__value;', header)
if list(map(int, order)) != list(range(count)):
    test.error(f"Unexpected virtual interface trigger order: {order}")

test.passes()
