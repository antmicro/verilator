#!/usr/bin/env python3
# DESCRIPTION: Verilator: Verilog Test driver/expect definition
#
# This program is free software; you can redistribute it and/or modify it
# under the terms of either the GNU Lesser General Public License Version 3
# or the Perl Artistic License Version 2.0.
# SPDX-FileCopyrightText: 2024 Wilson Snyder
# SPDX-License-Identifier: LGPL-3.0-only OR Artistic-2.0

import vltest_bootstrap

test.scenarios('dist')

if 'VERILATOR_TEST_NO_LINT_PY' in os.environ:
    test.skip("Skipping due to VERILATOR_TEST_NO_LINT_PY")
if not os.path.exists(test.root + "/.git"):
    test.skip("Not in a git repository")

test.run(cmd=["cd " + test.root + " && " + os.environ["MAKE"] + " lint-py"])

# The make target must report an earlier type error even when its last file passes.
bad = test.obj_dir + "/bad_annotation.py"
good = test.obj_dir + "/good_annotation.py"
test.write_wholefile(bad, '# mypy\nvalue: int = "wrong"\n')
test.write_wholefile(good, '# mypy\nvalue: int = 1\n')
programs = " ".join(os.path.relpath(path, test.root) for path in (bad, good))
test.run(cmd=[f'cd "{test.root}" && {os.environ["MAKE"]} lint-py-mypy PY_PROGRAMS="{programs}"'],
         logfile=test.run_log_filename,
         fails='any')
test.file_grep(test.run_log_filename, r'bad_annotation.py:2: error:')
test.file_grep(test.run_log_filename, r'mypy .*good_annotation.py')

test.passes()
