#!/usr/bin/env python3
# DESCRIPTION: Verilator: Verilog Test driver/expect definition
#
# This program is free software; you can redistribute it and/or modify it
# under the terms of either the GNU Lesser General Public License Version 3
# or the Perl Artistic License Version 2.0.
# SPDX-FileCopyrightText: 2024 Wilson Snyder
# SPDX-License-Identifier: LGPL-3.0-only OR Artistic-2.0

import vltest_bootstrap

test.scenarios('vlt_all')

test.compile(verilator_flags2=['--binary', '--timing', '-Wno-ASCRANGE'])

test.execute()

test.clean_objs()  # The second model has a different top and enables DPI and VPI.
test.compile(v_flags2=['t/t_vpi_deposit.cpp'],
             verilator_flags2=[
                 '--binary', '--top-module', 'exported', '+define+TEST_TOP_PORT', '--vpi',
                 '--public-flat-rw', '-Wno-ASCRANGE'
             ])
test.file_grep(test.obj_dir + '/' + test.vm_prefix + '.h', r'VL_IN8\(&external,3,0\)')
test.execute()

test.passes()
