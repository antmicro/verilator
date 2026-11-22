#!/usr/bin/env python3
# DESCRIPTION: Verilator: Verilog Test driver/expect definition
#
# This program is free software; you can redistribute it and/or modify it
# under the terms of either the GNU Lesser General Public License Version 3
# or the Perl Artistic License Version 2.0.
# SPDX-FileCopyrightText: 2026 Wilson Snyder
# SPDX-License-Identifier: LGPL-3.0-only OR Artistic-2.0

import json
import vltest_bootstrap

test.scenarios('vlt')

test.compile(verilator_flags2=['--binary', '--dump-tree-json'])

test.execute()

# LinkDot rebuilds symbols in reverse netlist order. Both instantiated consumers
# depend on api through their specialized method, and api re-exports definitions.
tree = test.glob_one(test.obj_dir + '/' + test.vm_prefix + '_*_param.tree.json')
modules = json.loads(test.file_contents(tree))['modulesp']
order = {mod['name']: i for i, mod in enumerate(reversed(modules))}
instantiated = {
    cell['modName']
    for mod in modules
    for cell in mod.get('stmtsp', []) if cell['type'] == 'CELL'
}
users = [
    mod['name'] for mod in modules if mod['origName'] == 'consumer' and mod['name'] in instantiated
]
if len(users) != 2 or not all(order['definitions'] < order['api'] < order[user] for user in users):
    test.error('Expected package suppliers before both consumers in bottom-up order')

test.passes()
