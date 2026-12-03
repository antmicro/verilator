#!/usr/bin/env python3
# DESCRIPTION: Verilator: Named events with startup edge simulation
# SPDX-FileCopyrightText: 2026 Wilson Snyder
# SPDX-License-Identifier: LGPL-3.0-only OR Artistic-2.0

import vltest_bootstrap

test.scenarios('simulator')
test.compile(verilator_flags2=['--binary', '--x-initial-edge'])
test.execute()
test.passes()
