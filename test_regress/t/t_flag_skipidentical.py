#!/usr/bin/env python3
# DESCRIPTION: Verilator: Verilog Test driver/expect definition
#
# This program is free software; you can redistribute it and/or modify it
# under the terms of either the GNU Lesser General Public License Version 3
# or the Perl Artistic License Version 2.0.
# SPDX-FileCopyrightText: 2024 Wilson Snyder
# SPDX-License-Identifier: LGPL-3.0-only OR Artistic-2.0

import vltest_bootstrap
import time

FileTimes = {}


def prep_output_file(filename):
    oldstats = os.path.getmtime(filename)
    if not oldstats:
        test.error("No output file found: " + filename)
    print("Old %s mtime=%d" % (filename, oldstats))
    FileTimes[filename] = oldstats


def check_times():
    for filename, oldtime in FileTimes.items():
        newstats = os.path.getmtime(filename)
        print("New %s mtime=%d" % (filename, newstats))
        if oldtime != newstats:
            test.error("--skip-identical was ignored -- regenerated %s" % (filename))


test.scenarios('vlt')

test.setenv('VERILATOR_DEBUG_SKIP_HASH', "1")
test.compile(verilator_flags2=['--stats'])

print("NOTE: use --debugi, as --debug in driver turns off skip-identical")

prep_output_file(test.obj_dir + "/V" + test.name + ".cpp")
prep_output_file(test.obj_dir + "/V" + test.name + "__stats.txt")

time.sleep(2)  # Or else it might take < 1 second to compile and see no diff.

print("\nTest skip without hash fallback")
test.setenv('VERILATOR_DEBUG_SKIP_IDENTICAL', "1")
test.setenv('VERILATOR_DEBUG_SKIP_HASH', "1")
test.compile(verilator_flags2=['--stats'])
check_times()

time.sleep(2)  # Or else it might take < 1 second to compile and see no diff.

print("\nTest skip with hash fallback")
os.utime(test.top_filename, None)
test.setenv('VERILATOR_DEBUG_SKIP_IDENTICAL', "1")
test.setenv('VERILATOR_DEBUG_SKIP_HASH', "")
test.compile(verilator_flags2=['--stats'])
check_times()

# Only generate the model here, so successive writes can land in one filesystem tick.
test.setenv('VERILATOR_DEBUG_SKIP_IDENTICAL', "")
test.top_filename = test.obj_dir + "/edited.sv"


def translate_source(value):
    with open(test.top_filename, "w", encoding="utf-8") as src:
        src.write(f"module t(output int value); assign value = {value}; endmodule\n")
    test.compile(verilator_flags2=['--skip-identical'],
                 make_main=False,
                 verilator_make_gmake=False)
    with open(test.obj_dir + "/" + test.vm_prefix + "__verFiles.dat", encoding="utf-8") as deps:
        for record in deps:
            if record.startswith("S ") and record.rstrip().endswith('/edited.sv"'):
                return record.split('"')[1]
    test.error("No translation record for edited.sv")
    return None


if translate_source(1) == translate_source(2):
    test.error("Same-length source edit reused the previous translation")

test.passes()
