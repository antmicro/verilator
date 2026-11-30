// DESCRIPTION: Verilator: Scalar logical inequality in an if with a released net
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0
module t;
  logic saved = 1;
  bit enable, value;
  wire pin = enable ? value : 1'bz;
  task automatic sample;
`ifdef DRIVE_ENABLE_CONTROL
    if (enable && saved != pin) saved = pin;
`elsif EXPLICIT_Z_CONTROL
    if (pin !== 1'bz && saved != pin) saved = pin;
`else
    if (saved != pin) saved = pin;
`endif
  endtask
  task automatic check_equal(input bit expect_zero, expect_one);
    bit zero, one;
    if (pin == 1'b0) zero = 1;
    if (pin == 1'b1) one = 1;
    if (zero != expect_zero || one != expect_one) $fatal(1, "incorrect equality result");
  endtask
  initial begin
    #1;
    sample();
    check_equal(0, 0);
    if (saved !== 1) $fatal(1, "floating input changed the saved value");
    enable = 1;
    #1;
    sample();
    check_equal(1, 0);
    if (saved !== 0) $fatal(1, "driven low was not sampled");
    value = 1;
    #1;
    sample();
    check_equal(0, 1);
    if (saved !== 1) $fatal(1, "driven high was not sampled");
    enable = 0;
    #1;
    sample();
    if (saved !== 1) $fatal(1, "release changed the saved value");
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
