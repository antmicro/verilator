#!/usr/bin/env python3
# DESCRIPTION: Verilator: fixed-period idle polls preserve Active/NBA ordering
# SPDX-FileCopyrightText: 2026 Wilson Snyder
# SPDX-License-Identifier: LGPL-3.0-only OR Artistic-2.0

from pathlib import Path

import vltest_bootstrap

test.scenarios('vlt')
for flags, enabled in (([], True), (["--vpi"], False)):
    test.compile(verilator_flags2=["--binary", "--timing", "--sched-zero-delay", *flags])
    tagged = any("vlIdlePollDelay(" in path.read_text()
                 for path in Path(test.obj_dir).glob("*.cpp"))
    if tagged != enabled:
        test.error(f"Idle-poll setting enabled={enabled} produced tagged={tagged}")
    test.execute(all_run_flags=["+boundary", "+hold_ns=100"], check_finished=False)
    test.file_grep(test.run_log_filename, r'PASS rises=2 end=100006100 fs')

test.passes()
