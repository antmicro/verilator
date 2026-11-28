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

test.scenarios('simulator')

test.compile(verilator_flags2=['--binary'])
test.execute()
if test.vlt:
    for method in ('get', 'peek'):
        logfile = test.obj_dir + '/' + method + '.log'
        test.execute(all_run_flags=['+BAD_' + method.upper()],
                     fails=True,
                     check_finished=False,
                     logfile=logfile)
        test.file_grep(logfile, 'Mailbox ' + method + ' message type mismatch')

if test.vlt:
    test.lint(verilator_flags2=['--timing', '+define+BAD_MESSAGE'], fails=True)
    message = 'Generic mailbox message must have a singular type (IEEE 1800-2023 15.4)'
    test.file_grep(test.compile_log_filename, re.escape(message))

test.passes()
