// DESCRIPTION: Verilator: Sample a released scalar inout in an if condition
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0
module pad_reader(inout wire pin, input bit override_high, output logic sampled);
  wire hold_n = override_high ? 1 : pin;
  task automatic check_sample(input bit expected, input int step);
    if (sampled != hold_n) sampled = hold_n;
    if (sampled !== expected) $fatal(1, "step %0d sampled=%b expected=%b", step, sampled, expected);
  endtask
  initial sampled = 1;
endmodule

module t;
  bit drive, value, override_high;
  tri [1:0] pins;
  tri1 pulled;
  wire sampled, other_sampled, pulled_sampled;
  assign pins[0] = drive ? value : 1'bz;
  assign pins[1] = drive ? 1'bz : value;
  pad_reader first(pins[0], override_high, sampled);
  pad_reader other(pins[1], 1'b0, other_sampled);
  pad_reader up(pulled, 1'b0, pulled_sampled);

  initial begin
    #1;
    first.check_sample(1, 0);
    other.check_sample(0, 0);
    up.check_sample(1, 0);
    drive = 1;
    #1;
    first.check_sample(0, 1);
    other.check_sample(0, 1);
    value = 1;
    #1;
    first.check_sample(1, 2);
    other.check_sample(0, 2);
    drive = 0;
    #1;
    first.check_sample(1, 3);
    other.check_sample(1, 3);
    drive = 1;
    value = 0;
    #1;
    first.check_sample(0, 4);
    other.check_sample(1, 4);
    drive = 0;
    #1;
    first.check_sample(0, 5);
    override_high = 1;
    #1;
    first.check_sample(1, 6);
    up.check_sample(1, 6);
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
