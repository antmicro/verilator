#!/usr/bin/env python3
# DESCRIPTION: Verilator: Verilog Test driver/expect definition
#
# This program is free software; you can redistribute it and/or modify it
# under the terms of either the GNU Lesser General Public License Version 3
# or the Perl Artistic License Version 2.0.
# SPDX-FileCopyrightText: 2026 Wilson Snyder
# SPDX-License-Identifier: LGPL-3.0-only OR Artistic-2.0

from pathlib import Path

import vltest_bootstrap

test.scenarios('vlt')

test.compile(verilator_flags2=['--binary', '--assert'])
log = test.obj_dir + "/reports.log"
test.execute(logfile=log, check_finished=True)
lines = Path(log).read_text(encoding="utf-8").splitlines()
reports = [line for line in lines if line.startswith("FINAL ")]
if reports != ["FINAL VALUE 2", "FINAL VALUE 3", "FINAL EDGE t.checks.final_edge 4"]:
    test.error(f"Unexpected postponed reports {reports}")

observed = [line for line in lines if line.startswith("OBSERVED ")]
if observed != ["OBSERVED t.checks.observed_scope 2", "OBSERVED t.checks.observed_scope 4"]:
    test.error(f"Unexpected observed reports {observed}")

test.passes()
