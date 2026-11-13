#!/usr/bin/env python3
# DESCRIPTION: Verilator: Unsupported bind scopes and array targets
#
# This program is free software; you can redistribute it and/or modify it
# under the terms of either the GNU Lesser General Public License Version 3
# or the Perl Artistic License Version 2.0.
# SPDX-FileCopyrightText: 2026 Wilson Snyder
# SPDX-License-Identifier: LGPL-3.0-only OR Artistic-2.0

import vltest_bootstrap

test.scenarios('vlt')
test.lint(verilator_flags2=['+define+DOTTED_SCOPE'], fails=True)
test.file_grep(test.compile_log_filename, 'Unsupported: Bind with instance list of a dotted scope')
test.file_cache_clear()
test.lint(fails=True)
test.file_grep(test.compile_log_filename, 'Unsupported: bind target')
test.file_grep(test.compile_log_filename,
               'Unsupported: bind to an element of a multidimensional instance array')

test.passes()
