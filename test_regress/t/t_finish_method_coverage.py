#!/usr/bin/env python3
# DESCRIPTION: Verilator: Verilog Test driver/expect definition
#
# This program is free software; you can redistribute it and/or modify it
# under the terms of either the GNU Lesser General Public License Version 3
# or the Perl Artistic License Version 2.0.
# SPDX-FileCopyrightText: 2026 Wilson Snyder
# SPDX-License-Identifier: LGPL-3.0-only OR Artistic-2.0

import vltest_bootstrap

test.scenarios('vlt_all')

test.compile(
    verilator_flags2=['--binary --coverage-line --coverage-branch --trace-vcd --trace-coverage'])
test.execute(all_run_flags=['+TAKEN', '+verilator+coverage+file+' + test.coverage_filename])
test.inline_checks()

test.execute(all_run_flags=['+LOOP', '+verilator+coverage+file+' + test.coverage_filename])
with open(test.top_filename, encoding="utf-8") as source:
    loop_line = next(i for i, line in enumerate(source, 1) if 'while (loop_condition())' in line)
test.file_grep(test.coverage_filename, rf"\x01l\x02{loop_line}\x01.*?\x01o\x02block.*?' 0$")

test.passes()
