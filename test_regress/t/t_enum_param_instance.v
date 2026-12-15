// DESCRIPTION: Verilator: Verilog Test module
//
// This file ONLY is placed under the Creative Commons Public Domain, for
// any use, without warranty, 2026 by Verilator Authors.
// SPDX-FileCopyrightText: 2026 Wilson Snyder
// SPDX-License-Identifier: CC0-1.0

module receiver #(parameter type State = logic, parameter int Width = 1,
                  parameter logic [Width-1:0] Init = '0) (input State data);
  initial begin
    #1;
    if (data !== State'(Init)) $stop;
  end
endmodule

module source #(parameter int Id = 0);
  typedef enum logic [2:0] {Idle = 3'b001, Ready = 3'b110} state_e;
  state_e data;
  initial data = Ready;
  receiver #(.State(state_e), .Width($bits(state_e)), .Init(Ready)) u_receiver(.data(data));
endmodule
module t;
  source #(.Id(1)) a();
  source #(.Id(2)) b();
  initial begin
    #2;
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
