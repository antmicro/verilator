#!/usr/bin/env python3
# DESCRIPTION: Verilator: Verilog Test driver/expect definition
#
# This program is free software; you can redistribute it and/or modify it
# under the terms of either the GNU Lesser General Public License Version 3
# or the Perl Artistic License Version 2.0.
# SPDX-FileCopyrightText: 2026 Wilson Snyder
# SPDX-License-Identifier: LGPL-3.0-only OR Artistic-2.0

from pathlib import Path

import vltest_bootstrap

from coverage_common import vlcov_bin

test.scenarios('vlt')
test.compile(verilator_flags2=['--binary', '--coverage-user', '-Werror-COVERIGN'])
database = test.obj_dir + '/coverage.dat'
test.execute(all_run_flags=['+verilator+coverage+file+' + database])
report = test.obj_dir + '/hier.log'
test.run(cmd=[vlcov_bin(), '--report', 'hier', database], logfile=report)
for comment in ('group first instance', 'changed after sampling', 'second instance',
                'a changed cross on a retired instance', 'a changed group on a retired instance'):
    test.file_grep(database, comment)
    test.file_grep(report, comment)
test.file_grep(report, r't\.cg\.p\s+: 100\.0% \(2/2\)')
test.file_grep(report, r't\.cg\.pq\s+: +50\.0% \(2/4\)')
test.file_grep_not(report, 'cross second instance')
# The legacy comment value remains available to point readers. Only Ic identifies
# option.comment for the hierarchy report; a regular point description also uses o.
records = Path(database).read_text(encoding="utf-8")
marker = '\x01Ic\x02'
test.file_grep(database, marker + r'\x01o\x02changed after sampling\x01')
test.file_grep_not(database, r'\x01o\x02[^\n]*\x01h\x02t\.cg\.q\.')
# Read records from the legacy writer (o only) and the interim writer (Ic text).
vintage = {
    'legacy': records.replace(marker, ''),
    'interim': records.replace(marker + '\x01o\x02',
                               '\x01Ic\x02').replace(marker + '\x01', '\x01')
}
for name, data in vintage.items():
    older = f'{test.obj_dir}/{name}.dat'
    Path(older).write_text(data, encoding="utf-8")
    old_report = f'{test.obj_dir}/{name}.log'
    test.run(cmd=[vlcov_bin(), '--report', 'hier', older, database], logfile=old_report)
    test.file_grep(old_report, r't\.cg\.p\s+: 100\.0% \(2/2\)')
    test.file_grep(old_report, r't\.cg\.pq\s+: +50\.0% \(2/4\)')
test.passes()
