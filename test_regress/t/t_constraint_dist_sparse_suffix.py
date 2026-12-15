#!/usr/bin/env python3
# DESCRIPTION: Verilator: Prune interleaved infeasible distribution values
#
# This program is free software; you can redistribute it and/or modify it
# under the terms of either the GNU Lesser General Public License Version 3
# or the Perl Artistic License Version 2.0.
# SPDX-FileCopyrightText: 2026 Wilson Snyder
# SPDX-License-Identifier: LGPL-3.0-only OR Artistic-2.0

import vltest_bootstrap

test.scenarios('vlt')

if not test.have_solver:
    test.skip("No constraint solver installed")

test.compile(verilator_flags2=["--binary"], make_main=False)

solver_log = test.obj_dir + '/solver.log'
test.execute(all_run_flags=['+verilator+solver+file+' + solver_log])
checks = test.file_contents(solver_log).count('(check-sat')
if not 0 < checks < 2000:
    test.error(f"Unexpected number of solver checks for four sparse samples: {checks}")

test.passes()
