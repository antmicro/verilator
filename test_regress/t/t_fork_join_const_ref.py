#!/usr/bin/env python3
# DESCRIPTION: Verilator: Verilog Test driver/expect definition
#
# This program is free software; you can redistribute it and/or modify it
# under the terms of either the GNU Lesser General Public License Version 3
# or the Perl Artistic License Version 2.0.
# SPDX-FileCopyrightText: 2026 Wilson Snyder
# SPDX-License-Identifier: LGPL-3.0-only OR Artistic-2.0

import json

import vltest_bootstrap

test.scenarios('simulator')

test.compile(verilator_flags2=['--binary', '--dumpi-tree-json', '1', '--dumpi-V3SchedTiming', '3'])

test.execute()

if test.vlt_all:
    # Fork helpers borrow the task inputs. Only the mutable counter may be written.
    expected = {'words': 'RD', 'flags': 'RD', 'updates': 'RW'}
    seen = set()

    def check_call(node):
        if node.get('type') == 'CCALL':
            for arg in node.get('argsp', []):
                name = arg.get('name')
                if arg.get('type') == 'VARREF' and name in expected:
                    seen.add(name)
                    if arg['access'] != expected[name]:
                        actual = arg['access']
                        test.error(
                            f"Fork argument {name}: got {actual}, expected {expected[name]}")
        return node

    tree = test.glob_one(test.obj_dir + '/' + test.vm_prefix + '_*_transform_forks.tree.json')
    json.loads(test.file_contents(tree), object_hook=check_call)
    if seen != set(expected):
        test.error(f"Missing fork arguments: {sorted(set(expected) - seen)}")

test.passes()
