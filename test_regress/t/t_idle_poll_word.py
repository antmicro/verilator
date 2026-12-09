#!/usr/bin/env python3
# DESCRIPTION: Verilator: Idle polling with packed constants and empty branches
# SPDX-FileCopyrightText: 2026 Wilson Snyder
# SPDX-License-Identifier: LGPL-3.0-only OR Artistic-2.0

from pathlib import Path

import vltest_bootstrap

test.scenarios('vlt')
for flags, enabled in ((["-O0"], False), ([], True)):
    test.compile(verilator_flags2=["--binary", "--timing", *flags])
    tagged = sum(path.read_text().count("vlIdlePollDelay(")
                 for path in Path(test.obj_dir).glob("*.cpp"))
    if tagged != (3 if enabled else 0):
        test.error(f"Idle-poll setting enabled={enabled} produced {tagged} tagged delays")
    test.execute()

test.passes()
