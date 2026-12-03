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

for mode in ('CLOSED', 'OPEN', 'CONTACTS'):
    test.compile(verilator_flags2=['--binary', '--top', 't', '+define+' + mode])
    test.execute(check_finished=True)

for mode in ('MIXED', 'MISSING', 'FORCED', 'CONTENDED', 'SHORTED'):
    test.compile(verilator_flags2=['--binary', '--top', 't', '-Wno-fatal', '+define+' + mode],
                 fails=True)
    test.file_grep(test.compile_log_filename, r'Unsupported: tranif0 with a variable control')

test.passes()
