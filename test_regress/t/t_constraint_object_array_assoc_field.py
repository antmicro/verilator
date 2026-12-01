#!/usr/bin/env python3
# DESCRIPTION: Verilator: Rebind and freeze associative-array fields of allocated objects
#
# This program is free software; you can redistribute it and/or modify it
# under the terms of either the GNU Lesser General Public License Version 3
# or the Perl Artistic License Version 2.0.
# SPDX-FileCopyrightText: 2026 Wilson Snyder
# SPDX-License-Identifier: LGPL-3.0-only OR Artistic-2.0

import vltest_bootstrap

test.scenarios('simulator')

if not test.have_solver:
    test.skip("No constraint solver installed")

test.compile(verilator_flags2=["--binary"], make_main=False)

test.execute(all_run_flags=['+verilator+wno+unsatconstr+1'])

test.passes()
