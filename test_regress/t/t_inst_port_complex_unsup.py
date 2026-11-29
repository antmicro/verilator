#!/usr/bin/env python3
# DESCRIPTION: Verilator: Verilog Test driver/expect definition
#
# This program is free software; you can redistribute it and/or modify it
# under the terms of either the GNU Lesser General Public License Version 3
# or the Perl Artistic License Version 2.0.
# SPDX-FileCopyrightText: 2026 Wilson Snyder
# SPDX-License-Identifier: LGPL-3.0-only OR Artistic-2.0

import vltest_bootstrap

test.scenarios('vlt')

test.lint(fails=True, expect_filename=test.golden_filename)

# The parser diagnoses ANSI forms first. Exercise the non-ANSI checks at linkage as well.
test.lint(fails=True,
          verilator_flags2=['+define+NONANSI_ONLY', '--top-module', 't'],
          expect_filename=test.golden_filename.replace('.out', '_nonansi.out'))

test.passes()
