#!/usr/bin/env python3
# DESCRIPTION: Verilator: Resolve indexed hierarchical names in their selected scope
#
# This program is free software; you can redistribute it and/or modify it
# under the terms of either the GNU Lesser General Public License Version 3
# or the Perl Artistic License Version 2.0.
# SPDX-FileCopyrightText: 2026 Wilson Snyder
# SPDX-License-Identifier: LGPL-3.0-only OR Artistic-2.0

import vltest_bootstrap

test.scenarios('vlt')

test.compile(verilator_flags2=['--binary', '+define+UNSELECTED'])
test.execute()

for mode, line in [('BEFORE', 8), ('AFTER', 20), ('SELECTED', 29), ('NESTED', 31)]:
    test.lint(fails=True, verilator_flags2=['--timing', '+define+' + mode])
    test.file_cache_clear()
    test.file_grep(
        test.compile_log_filename,
        rf"^%Error: t/t_gen_scope_xmr_bad\.v:{line}:\d+: Can't find definition of 'outer_net'")

test.passes()
