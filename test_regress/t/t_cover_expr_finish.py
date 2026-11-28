#!/usr/bin/env python3
# DESCRIPTION: Verilator: Check expression coverage across a terminating statement
#
# This program is free software; you can redistribute it and/or modify it
# under the terms of either the GNU Lesser General Public License Version 3
# or the Perl Artistic License Version 2.0.
# SPDX-FileCopyrightText: 2026 Wilson Snyder
# SPDX-License-Identifier: LGPL-3.0-only OR Artistic-2.0

import vltest_bootstrap

test.scenarios('vlt_all')
test.compile(verilator_flags2=['--binary', '--coverage-expr'])
for flags, first, second in ((['+A', '+B'], 1, 1), (['+B'], 0, 0)):
    coverage = f'{test.obj_dir}/coverage_{first}.dat'
    test.execute(all_run_flags=[*flags, '+verilator+coverage+file+' + coverage])
    test.file_grep(coverage, rf'\(a==1 && b==1\) => 1.*\x27 {first}$')
    test.file_grep(coverage, rf'\(a==1\) => 1.*\x27 {second}$')

test.passes()
