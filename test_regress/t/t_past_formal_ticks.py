#!/usr/bin/env python3
# DESCRIPTION: Verilator: Verilog Test driver/expect definition
#
# This program is free software; you can redistribute it and/or modify it
# under the terms of either the GNU Lesser General Public License Version 3
# or the Perl Artistic License Version 2.0.
# SPDX-FileCopyrightText: 2026 Wilson Snyder
# SPDX-License-Identifier: LGPL-3.0-only OR Artistic-2.0

import vltest_bootstrap

test.scenarios('simulator')

test.compile(verilator_flags2=['--binary', '--assert'])
test.execute()

if test.vlt_all:
    for define, diagnostic in [('ZERO_TICKS', 'must be >= 1'),
                               ('VARIABLE_TICKS', 'must be constant')]:
        test.lint(verilator_flags2=['--timing', '--assert', '+define+' + define], fails=True)
        test.file_cache_clear()
        test.file_grep(test.compile_log_filename, r'\$past tick value ' + diagnostic)

test.passes()
