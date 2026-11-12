#!/usr/bin/env python3
# DESCRIPTION: Verilator: Verilog Test driver/expect definition
#
# This program is free software; you can redistribute it and/or modify it
# under the terms of either the GNU Lesser General Public License Version 3
# or the Perl Artistic License Version 2.0.
# SPDX-FileCopyrightText: 2026 Wilson Snyder
# SPDX-License-Identifier: LGPL-3.0-only OR Artistic-2.0

import vltest_bootstrap

if not test.have_solver:
    test.skip("No constraint solver installed")

test.scenarios('simulator')

test.compile(verilator_flags2=['--binary'])

if test.vlt or test.vltmt:
    solver_log = test.obj_dir + '/solver.log'
    test.execute(all_run_flags=['+verilator+solver+file+' + solver_log])
    test.file_grep_count(solver_log, r'^  \(declare-fun __Vvalues_size \(\)', 6)
else:
    test.execute()

test.passes()
