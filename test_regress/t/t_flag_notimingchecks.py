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

# The shared input.vc disables timing checks. This test selects its own timing-check mode.
test.v_flags = []

flags = ['--binary', '--assert']
prefix = test.vm_prefix
for disabled in (False, True):
    test.vm_prefix = prefix + ('_off' if disabled else '_on')
    test.compile(verilator_flags2=flags + (['+notimingchecks'] if disabled else []))
    test.execute(all_run_flags=['+expect_no_checks'] if disabled else [])
    test.file_cache_clear()
    test.file_grep_count(test.run_log_filename, r'\$width timing violation', 0 if disabled else 1)
    test.file_grep_count(test.run_log_filename, r'\$period timing violation', 0 if disabled else 1)

test.passes()
