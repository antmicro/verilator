#!/usr/bin/env python3
# DESCRIPTION: Verilator: Verilog Test driver/expect definition
#
# This program is free software; you can redistribute it and/or modify it
# under the terms of either the GNU Lesser General Public License Version 3
# or the Perl Artistic License Version 2.0.
# SPDX-FileCopyrightText: 2026 Wilson Snyder
# SPDX-License-Identifier: LGPL-3.0-only OR Artistic-2.0

import os
import vltest_bootstrap

test.scenarios('vlt')

test.run(logfile=test.obj_dir + "/pli_compile.log",
         cmd=[os.environ['CXX'], *test.pli_flags, test.pli_filename])
flags = ["--vpi-lib", test.obj_dir + "/libvpi.so"]
for case in ['disabled', 'link', 'width']:
    options = ['--no-vpi'] if case == 'disabled' else ['+define+BAD_' + case.upper()]
    test.lint(verilator_flags2=flags + options,
              fails=True,
              expect_filename='t/' + test.name + '_' + case + '.out')

test.compile(verilator_flags2=['--binary'] + flags)
test.execute(expect_filename=test.golden_filename)
test.passes()
