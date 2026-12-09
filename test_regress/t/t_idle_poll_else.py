#!/usr/bin/env python3
# DESCRIPTION: Verilator: recognize a fixed-period poll in the else arm
# SPDX-FileCopyrightText: 2026 Wilson Snyder
# SPDX-License-Identifier: LGPL-3.0-only OR Artistic-2.0

from pathlib import Path

import vltest_bootstrap

test.scenarios('vlt')
test.compile(verilator_flags2=["--binary", "--timing"])
test.execute()
count = sum(path.read_text().count("vlIdlePollDelay(")
            for path in Path(test.obj_dir).glob("*.cpp"))
if count != 2:
    test.error(f"Expected both idle loops to be recognized, found {count}")
test.passes()
