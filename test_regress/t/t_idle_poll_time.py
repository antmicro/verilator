#!/usr/bin/env python3
# DESCRIPTION: Verilator: Event controls that observe idle time slots
# SPDX-FileCopyrightText: 2026 Wilson Snyder
# SPDX-License-Identifier: LGPL-3.0-only OR Artistic-2.0

import vltest_bootstrap

test.scenarios('vlt')
for use_wait in (0, 1):
    test.compile(verilator_flags2=["--binary", "--timing", f"-GUSE_WAIT={use_wait}"])
    test.execute()
test.passes()
