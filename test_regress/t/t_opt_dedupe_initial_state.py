#!/usr/bin/env python3
# DESCRIPTION: Check deduplication of clocked two- and four-state registers
#
# This program is free software; you can redistribute it and/or modify it
# under the terms of either the GNU Lesser General Public License Version 3
# or the Perl Artistic License Version 2.0.
# SPDX-FileCopyrightText: 2026 Wilson Snyder, 2026 The Verilator Authors
# SPDX-License-Identifier: LGPL-3.0-only OR Artistic-2.0

import vltest_bootstrap

test.scenarios('vlt_all')

test.compile(verilator_flags2=['--binary', '--x-initial', 'unique'])
test.execute(all_run_flags=['+verilator+rand+reset+1'], check_finished=True)

test.passes()
