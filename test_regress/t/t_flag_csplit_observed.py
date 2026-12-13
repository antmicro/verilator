#!/usr/bin/env python3
# DESCRIPTION: Verilator: Verilog Test driver/expect definition
#
# This program is free software; you can redistribute it and/or modify it
# under the terms of either the GNU Lesser General Public License Version 3
# or the Perl Artistic License Version 2.0.
# SPDX-FileCopyrightText: 2026 Wilson Snyder
# SPDX-License-Identifier: LGPL-3.0-only OR Artistic-2.0

import re

import vltest_bootstrap

test.scenarios("vlt")

test.compile(
    verilator_flags2=["--binary", "--assert", "--output-split-cfuncs", "20", "-fno-inline-cfuncs"])

sources = [test.file_contents(f) for f in test.glob_some(test.obj_dir + "/*.cpp")]
for region in ("obs", "react"):
    pattern = rf"__eval_body__{region}__[0-9]+\(.*\)\s*{{"
    if sum(len(re.findall(pattern, source)) for source in sources) < 2:
        test.error(f"Expected split evaluation functions for {region}")

test.execute()

test.passes()
