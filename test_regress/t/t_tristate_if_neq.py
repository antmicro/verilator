#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 Wilson Snyder, 2026 The Verilator Authors
# SPDX-License-Identifier: LGPL-3.0-only OR Artistic-2.0

import vltest_bootstrap

test.scenarios('vlt')
test.compile(verilator_flags2=['--binary', '--timing'])
test.execute(check_finished=True)
test.passes()
