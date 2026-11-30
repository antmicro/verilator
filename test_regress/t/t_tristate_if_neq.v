// DESCRIPTION: Verilator: Scalar logical inequality in an if with a released net
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0
module t;
  logic saved = 1;
  bit enable, value;
  wire pin = enable ? value : 1'bz;
  typedef struct packed {bit sample;} two_state_t;
  two_state_t binary_value;
  assign binary_value = enable ? value : 1'bz;
  bit response, gate;
  int calls;

  function automatic bit probe();
    ++calls;
    return response;
  endfunction

  task automatic check_short_circuit;
    bit a, b, c, d, e;
    int previous;
    previous = calls;
    if ((pin == 1'b0) && probe()) a = 1;
    if (a !== (enable && !value && response)
        || calls != previous + int'(!enable || !value)) $stop;
    previous = calls;
    if ((pin == 1'b0) || probe()) b = 1;
    if (b !== ((enable && !value) || response)
        || calls != previous + int'(!enable || value)) $stop;
    previous = calls;
    if ((gate && pin == 1'b0) && probe()) c = 1;
    if (c !== (gate && enable && !value && response)
        || calls != previous + int'(gate && (!enable || !value))) $stop;
    previous = calls;
    if (((pin != 1'b0) || probe()) && probe()) d = 1;
    if (d !== response
        || calls != previous + int'(!(enable && value))
                             + int'(!(enable && !value && !response))) $stop;
    previous = calls;
    if (!(gate && pin == 1'b0) && probe()) e = 1;
    if (e !== ((!gate || (enable && value)) && response)
        || calls != previous + int'(!(gate && enable && !value))) $stop;
  endtask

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
    bit zero, one, binary_zero;
    if (pin == 1'b0) zero = 1;
    if (pin == 1'b1) one = 1;
    if (binary_value.sample == 1'b0) binary_zero = 1;
    if (binary_zero != (!enable || !value)) $stop;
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
    for (int i = 0; i < 16; ++i) begin
      {gate, enable, value, response} = 4'(i);
      #1;
      check_short_circuit();
    end
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
