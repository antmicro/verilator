// DESCRIPTION: Verilator: Verilog Test module
//
// This file ONLY is placed under the Creative Commons Public Domain, for
// any use, without warranty, 2026 by Verilator Authors.
// SPDX-FileCopyrightText: 2026 Wilson Snyder
// SPDX-License-Identifier: CC0-1.0

// verilator lint_off WIDTHEXPAND
// verilator lint_off WIDTHTRUNC

module t;
  int visits;
  function automatic int pick();
    visits++;
    return 1;
  endfunction
  task automatic write_wide(output logic [63:0] value);
    value = 64'h12345678_89abcdef;
  endtask
  task automatic write_byte(output logic [7:0] value);
    value = 8'hfe;
  endtask
  task automatic incr(inout logic [63:0] value);
    if (value !== 64'h00000000_89abcdef) $stop;
    value += 1;
  endtask
  initial begin
    logic [31:0] q[$];
    logic [31:0] a[int];
    logic [31:0] d[];
    q = '{0, 0, 0};
    d = new[3];
    write_wide(q[pick()]);
    if (visits != 1 || q[1] !== 32'h89abcdef) $stop;
    // Deliberately use an impure index to check that copy-in and copy-out share it.
    // verilator lint_off SIDEEFFECT
    incr(q[pick()]);
    // verilator lint_on SIDEEFFECT
    if (visits != 2 || q[1] !== 32'h89abcdf0) $stop;
    write_byte(q[pick()]);
    if (visits != 3 || q[1] !== 32'h000000fe) $stop;
    write_wide(a[pick()]);
    if (visits != 4 || a[1] !== 32'h89abcdef) $stop;
    write_wide(d[pick()]);
    if (visits != 5 || d[1] !== 32'h89abcdef) $stop;
    if (q[0] != 0 || q[2] != 0 || d[0] != 0 || d[2] != 0) $stop;
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
