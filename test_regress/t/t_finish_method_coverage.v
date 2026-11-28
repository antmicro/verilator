// DESCRIPTION: Verilator: Verilog Test module
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 Wilson Snyder
// SPDX-License-Identifier: CC0-1.0

module t;
  int entered;

  function automatic void stop_now(bit taken);  // CHECK_COVER(0,"t","block",1)
    if (taken) begin  // CHECK_COVER(0,"t","if",1)
      // CHECK_COVER(-1,"t","else",0)
      if (1) begin  // CHECK_COVER(0,"t","if",1)
        ++entered;
        $finish;
      end
    end
    if (1) begin  // CHECK_COVER(0,"t","if",0)
      ++entered;
    end
    if (taken) begin  // CHECK_COVER(0,"t","if",0)
      ++entered;
    end
  endfunction

  task automatic call_stop(bit taken);  // CHECK_COVER(0,"t","block",1)
    if (taken) begin  // CHECK_COVER(0,"t","if",1)
      // CHECK_COVER(-1,"t","else",0)
      ++entered;
      case (entered)
        1: begin  // CHECK_COVER(0,"t","case",1)
          stop_now(taken);
        end
        default: begin  // CHECK_COVER(0,"t","case",0)
          ++entered;
        end
      endcase
      ++entered;
    end
  endtask

  function automatic bit loop_condition();
    stop_now(1);
    return 0;
  endfunction

  initial begin  // CHECK_COVER(0,"t","block",1)
    #1;
    if ($test$plusargs("LOOP")) begin
      while (loop_condition()) begin
        ++entered;
      end
    end
    if ($test$plusargs("TAKEN")) begin  // CHECK_COVER(0,"t","if",1)
      // CHECK_COVER(-1,"t","else",0)
      call_stop(1);
    end
    ++entered;
  end

  final begin
    if (entered != ($test$plusargs("LOOP") ? 1 : 2)) $stop;
    $write("*-* All Finished *-*\n");
  end
endmodule
