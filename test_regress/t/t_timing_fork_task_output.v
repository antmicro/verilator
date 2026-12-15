// DESCRIPTION: Verilator: Verilog Test module
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 The Verilator Contributors
// SPDX-License-Identifier: CC0-1.0

// verilog_format: off
`define stop $stop
`define checkd(gotv, expv) \
  do if ((gotv) !== (expv)) begin $write("%%Error: %s:%0d: got=%0d exp=%0d\n", `__FILE__, `__LINE__, (gotv), (expv)); `stop; end while (0)
// verilog_format: on

module t;
  int lateValue, lateFuncValue;

  task automatic readValue(input int delayTicks, input int data, output int value);
    repeat (delayTicks) #1;
    value = data;
  endtask

  task automatic raceRead(input int delayTicks, input int data, output int value,
                          inout int attempts);
    fork
      begin
        fork
          begin
            int readback;
            readValue(delayTicks, data, readback);
            value = readback;
            attempts++;
          end
          begin
            #4;
            value = -1;
          end
        join_any
        disable fork;
      end
    join
  endtask

  function automatic int backgroundFunc(output int value);
    backgroundFunc = 1;
    value = 2;
    fork
      begin
        #2;
        backgroundFunc = 6;
        value = 7;
        lateFuncValue = backgroundFunc + value;
      end
    join_none
  endfunction

  task automatic background(output int value, inout int tally);
    value = 3;
    fork
      begin
        #2;
        value = 8;
        tally++;
        lateValue = value + tally;
      end
    join_none
  endtask

  class reader;
    virtual task checkRead(input int delayTicks, input int data);
      int value;
      int attempts = 0;
      raceRead(delayTicks, data, value, attempts);
      `checkd(value, data);
      `checkd(attempts, 1);
    endtask
  endclass

  initial begin
    reader r;
    int fast, slow, pendingValue, funcResult, funcValue;
    automatic int nFast = 10, nSlow = 20, tally = 4;
    fork
      raceRead(1, 42, fast, nFast);
      raceRead(8, 99, slow, nSlow);
    join
    if ($time != 4 || fast != 42 || nFast != 11 || slow != -1 || nSlow != 20) $stop;
    background(pendingValue, tally);
    funcResult = backgroundFunc(funcValue);
    if (pendingValue != 3 || tally != 4 || funcResult != 1 || funcValue != 2) $stop;
    #5;
    if (lateValue != 13 || pendingValue != 3 || tally != 4 || slow != -1) $stop;
    if (lateFuncValue != 13 || funcResult != 1 || funcValue != 2) $stop;
    // Two calls through one object must return their own outputs.
    r = new;
    fork
      r.checkRead(1, 9);
      r.checkRead(2, 19);
    join
    `checkd($time, 11);
    $write("*-* All Finished *-*\n");
    $finish;
  end
endmodule
