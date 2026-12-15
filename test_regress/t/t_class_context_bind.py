#!/usr/bin/env python3
# DESCRIPTION: Verilator: Verilog Test driver/expect definition
#
# This program is free software; you can redistribute it and/or modify it
# under the terms of either the GNU Lesser General Public License Version 3
# or the Perl Artistic License Version 2.0.
# SPDX-FileCopyrightText: 2026 Wilson Snyder
# SPDX-License-Identifier: LGPL-3.0-only OR Artistic-2.0

import vltest_bootstrap

test.scenarios('simulator')

test.compile(verilator_flags2=['--binary'])

test.execute()

# A class that uses no member of its interface gets no instance reference
test.file_grep(test.obj_dir + "/" + test.vm_prefix + "_ifc__03A__03AC.h", r'__Vinstance')
test.file_grep_not(test.obj_dir + "/" + test.vm_prefix + "_local_ifc__03A__03APkt.h",
                   r'__Vinstance')
test.file_grep(test.obj_dir + "/" + test.vm_prefix + "_clk_ifc__03A__03ADrv.h", r'__Vinstance')

test.passes()
