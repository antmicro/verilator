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

test.compile(verilator_flags2=['--binary', '--stats', '--top-module', 'tb'])

test.execute(check_finished=True)

root_cpp = test.glob_one(test.obj_dir + "/" + test.vm_prefix + "___024root__0.cpp")
test.file_grep_count(root_cpp, r'::VlWide<512>/\*16383:0\*/\s+\S*__Vtemp_\d+;', 1)

test.passes()
