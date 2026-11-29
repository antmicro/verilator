// DESCRIPTION: Observe first blocking and nonblocking writes locally and through a port
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0
module watcher #(parameter W = 6)
  (input logic [W-1:0] value, input bit gate, output int whole, upper, gated);
  always @(value) ++whole;
  always @(value[W-1 -: 2]) ++upper;
  always @(value iff gate) ++gated;
endmodule

module writer #(parameter W = 6, parameter bit StartWithX = 0) (output bit done);
  logic [W-1:0] value;
  bit gate;
  int whole, upper, gated, local_whole;
  watcher #(W) obs(.*);
  always @(value) ++local_whole;

  task automatic check(int count, high, enabled);
    if (whole != count || local_whole != count || upper != high || gated != enabled)
      $fatal(1, "%m at %0t counts %0d %0d %0d %0d", $time, whole, local_whole, upper, gated);
  endtask

  if (StartWithX) begin
    initial begin
      #1 gate = 1;
      value = 'x;
      #1;
      check(0, 0, 0);
      value = #1 '0;
      #0;
      check(1, 1, 1);
      gate = 0;
      value = '0;
      #1;
      check(1, 1, 1);
      value = 1;
      #1;
      check(2, 1, 1);
      done = 1;
    end
  end else begin
    initial begin
      #1 gate = 1;
      value <= '0;
      value = '0;
      #0;
      check(1, 1, 1);
      #1;
      check(1, 1, 1);
      gate = 0;
      value = 1;
      value <= '1;
      #0;
      check(2, 1, 1);
      #1;
      check(3, 2, 1);
      done = 1;
    end
  end
endmodule

module interleaved_writer #(parameter W = 6) (output bit done);
  logic [W-1:0] value;
  bit [W-1:0] data;
  bit nba_req, blocking_req, nba_x, blocking_x, gate;
  int whole, upper, gated;
  watcher #(W) obs(.*);

  always @(posedge nba_req) begin
    if (nba_x) value <= 'x;
    else value <= data;
  end
  always @(posedge blocking_req) begin
    if (blocking_x) value = 'x;
    else value = data;
  end

  task automatic pulse(bit use_nba, set_x);
    if (use_nba) nba_x = set_x;
    else blocking_x = set_x;
    #1;
    if (use_nba) nba_req = 1;
    else blocking_req = 1;
    #1;
    nba_req = 0;
    blocking_req = 0;
  endtask

  task automatic check(int count, high, enabled);
    if (whole != count || upper != high || gated != enabled)
      $fatal(1, "%m at %0t expected %0d/%0d/%0d got %0d/%0d/%0d",
             $time, count, high, enabled, whole, upper, gated);
  endtask

  initial begin
    #1 gate = 1;
    pulse(1, 1);
    check(0, 0, 0);
    pulse(0, 0);
    check(1, 1, 1);
    data = 1;
    pulse(1, 0);
    check(2, 1, 2);
    gate = 0;
    pulse(0, 1);
    check(3, 2, 2);
    gate = 1;
    pulse(1, 1);
    check(3, 2, 2);
    pulse(1, 0);
    check(4, 3, 3);
    pulse(0, 0);
    check(4, 3, 3);

    // Check the blocking store before the NBA commit in the same time slot.
    blocking_x = 1;
    nba_x = 0;
    #1 blocking_req = 1;
    #0;
    check(5, 4, 4);
    nba_req = 1;
    #1;
    check(6, 5, 5);
    done = 1;
  end
endmodule

module t;
  bit [5:0] done;
  logic [5:0] value;
  bit [5:0] data;
  bit previous;
  int whole, high;
  always @(value) ++whole;
  always @(value[5:3]) ++high;
  bit select_input;
  logic [5:0] selected, other;
  int selected_whole, selected_high;
  always @(select_input) begin
    if (select_input) selected = '0;
    else selected = other;
  end
  always @(selected) ++selected_whole;
  always @(selected[5:3]) ++selected_high;
  writer #(6, 0) a(done[0]);
  writer #(6, 1) b(done[1]);
  writer #(97, 0) c(done[2]);
  writer #(97, 1) d(done[3]);
  interleaved_writer #(6) e(done[4]);
  interleaved_writer #(97) f(done[5]);
  initial begin
    wait (&done);
    if (selected_whole != 0 || selected_high != 0) $fatal(1, "quiet input");
    select_input = 1;
    #1;
    if (selected_whole != 1 || selected_high != 1) $fatal(1, "first selected write");
    previous = bit'(value);
    data = previous ? 2 : 3;
    #1;
    value = (bit'(value) == previous) ? data : value;
    #1;
    if (whole != 1 || high != 1) $fatal(1, "first conditional write %0d/%0d", whole, high);
    value = data;
    #1;
    if (whole != 1 || high != 1) $fatal(1, "repeated conditional write %0d/%0d", whole, high);
    $write("*-* All Finished *-*\n");
    $finish;
  end
endmodule
