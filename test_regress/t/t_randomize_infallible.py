#!/usr/bin/env python3
# DESCRIPTION: Verilator: Verilog Test driver/expect definition
#
# This program is free software; you can redistribute it and/or modify it
# under the terms of either the GNU Lesser General Public License Version 3
# or the Perl Artistic License Version 2.0.
# SPDX-FileCopyrightText: 2026 Wilson Snyder
# SPDX-License-Identifier: LGPL-3.0-only OR Artistic-2.0

import vltest_bootstrap

test.scenarios('vlt_all')

test.compile(make_main=False,
             make_top_shell=False,
             verilator_flags2=['--binary', '--top-module', 't'])
test.execute()

# An ordinary solve that always succeeds needs no per-call backup of the queue.
for filename in test.glob_some(test.obj_dir + '/' + test.vm_prefix + '*.cpp'):
    test.file_grep_not(filename, r'__VrandSnapshot|__Vsaved_')

test.passes()
