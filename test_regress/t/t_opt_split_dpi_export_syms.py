#!/usr/bin/env python3
# DESCRIPTION: Verilator: Verilog Test driver/expect definition
#
# SPDX-FileCopyrightText: 2026 Wilson Snyder, 2026 The Verilator Authors
# SPDX-License-Identifier: CC0-1.0

import vltest_bootstrap

test.scenarios('simulator')

test.compile(verilator_flags2=['--binary', '--output-split-cfuncs', '12'])
if test.vlt_all:
    test.file_grep(test.obj_dir + '/V' + test.name + '_p__0.cpp',
                   r'__Vdpiexp_accumulate_\w+__outline')
test.execute()

test.passes()
