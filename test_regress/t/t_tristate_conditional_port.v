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
    tri pin;
    wire sampled;
    assign pin = drive ? value : 1'bz;
    pad_reader reader(pin, override_high, sampled);
    initial begin
        #1; reader.check_sample(1, 0);
        drive = 1;
        #1; reader.check_sample(0, 1);
        value = 1;
        #1; reader.check_sample(1, 2);
        drive = 0;
        #1; reader.check_sample(1, 3);
        drive = 1; value = 0;
        #1; reader.check_sample(0, 4);
        drive = 0;
        #1; reader.check_sample(0, 5);
        override_high = 1;
        #1; reader.check_sample(1, 6);
        $display("*-* All Finished *-*");
        $finish;
    end
endmodule
