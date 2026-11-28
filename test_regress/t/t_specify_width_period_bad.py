#!/usr/bin/env python3
# DESCRIPTION: Verilator: Verilog Test driver/expect definition
#
# This program is free software; you can redistribute it and/or modify it
# under the terms of either the GNU Lesser General Public License Version 3
# or the Perl Artistic License Version 2.0.
# SPDX-FileCopyrightText: 2026 Wilson Snyder
# SPDX-License-Identifier: LGPL-3.0-only OR Artistic-2.0

import shutil

import vltest_bootstrap

test.scenarios('vlt')
test.top_filename = 't/t_specify_width_period.v'
flags = ['--top-module', 'invalid_checks', '+define+TEST_BAD']
test.lint(verilator_flags2=flags + ['+define+TEST_BAD_PARAM'], fails=True)
param_log = test.obj_dir + '/invalid_parameter.log'
shutil.copyfile(test.compile_log_filename, param_log)
test.file_grep(param_log,
               r"Parameter values and generate conditions cannot use specparam 'invalid_limit'")
test.lint(verilator_flags2=flags, fails=True)
test.file_grep(test.compile_log_filename, r'Timing check limit and threshold must be nonnegative')

test.file_cache_clear()
test.lint(verilator_flags2=[
    '--top-module', 'unsupported_checks', '+define+TEST_UNSUPPORTED', '-Wwarn-SPECIFYIGN'
],
          fails=True)
test.file_grep_count(test.compile_log_filename, 'Ignoring timing check on a vector terminal', 1)
test.file_grep_count(test.compile_log_filename,
                     'Ignoring timing check with explicit edge descriptors', 2)

test.file_cache_clear()
test.lint(verilator_flags2=['--top-module', 'invalid_ranges', '+define+TEST_BAD_RANGE'],
          fails=True)
test.file_grep_count(test.compile_log_filename,
                     'Specify parameter cannot determine a declaration range', 2)

test.passes()
