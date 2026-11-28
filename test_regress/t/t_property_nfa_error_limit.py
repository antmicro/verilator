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

test.compile(timing_loop=True, verilator_flags2=['--assert', '--timing'])

test.execute(all_run_flags=['+verilator+error+limit+10'], expect_filename=test.golden_filename)

# The second report at time seven reaches the limit within a single clock tick.
test.execute(fails=True,
             all_run_flags=['+verilator+error+limit+3'],
             expect_filename=test.t_dir + '/' + test.name + '_limit3.out')

test.passes()
