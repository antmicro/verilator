#!/usr/bin/env python3
# DESCRIPTION: Verilator: Restrict implicit hierarchical nets to valid declaration sites and scopes
#
# This program is free software; you can redistribute it and/or modify it
# under the terms of either the GNU Lesser General Public License Version 3
# or the Perl Artistic License Version 2.0.
# SPDX-FileCopyrightText: 2024 Wilson Snyder
# SPDX-License-Identifier: LGPL-3.0-only OR Artistic-2.0

import vltest_bootstrap

test.scenarios('vlt')

test.lint()
for mode, location, reason in (
    ('BAD_OUTER', '10:35', r"dotted variable/method: 't\.branch\.outer_net'"),
    ('BAD_LOCAL', '24:28', r"dotted variable/method: 't\.local_net'"),
    ('BAD_UNDECLARED', '26:28', r"dotted variable/method: 't\.never_declared'"),
    ('BAD_INDEXED_SCOPE', '43:46', r"definition of 'selected'"),
    ('BAD_NETTYPE', '52:10', r"implicit disabled with `default_nettype: 'blocked'"),
):
    test.lint(fails=True, verilator_flags2=['+define+' + mode])
    test.file_cache_clear()
    test.file_grep(test.compile_log_filename,
                   rf"^%Error: t/t_implicit_hier_scope_bad\.v:{location}: .*{reason}")

test.passes()
