#!/usr/bin/env python3
# DESCRIPTION: Verilator: Verilog Test driver/expect definition
#
# This program is free software; you can redistribute it and/or modify it
# under the terms of either the GNU Lesser General Public License Version 3
# or the Perl Artistic License Version 2.0.
# SPDX-FileCopyrightText: 2024 Wilson Snyder
# SPDX-License-Identifier: LGPL-3.0-only OR Artistic-2.0

import vltest_bootstrap

test.scenarios('linter')

test.leak_check_disable()

test.lint(fails=True, expect_filename=test.golden_filename)

# Check the parser diagnostic independently of lexer errors.
test.lint(top_filename="t/t_fuzz_eof_bad_module.v",
          fails=True,
          expect_filename="t/t_fuzz_eof_bad_module.out")

test.passes()
