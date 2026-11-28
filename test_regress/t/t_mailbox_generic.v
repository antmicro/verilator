// DESCRIPTION: Verilator: Verilog Test module
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 Antmicro
// SPDX-License-Identifier: CC0-1.0

package pkg;
  class item;
    int value;
  endclass
  class writer extends mailbox;
    task send_text(string value);
      super.put(value);
    endtask
  endclass
  class holder;
    mailbox queue = new(2);
  endclass
endpackage

module t;
  typedef bit signed [31:0] word_t;
  typedef struct packed signed { bit [11:0] first; bit [19:0] second; } split_t;
  typedef enum int { E } choice_t;
  typedef mailbox box_t;
  pkg::holder h;
  pkg::writer writer;
  pkg::item sent, received;
  box_t alias_handle;
  std::mailbox #() empty_box;
  int n;
  word_t word_value;
  split_t split;
  logic signed [31:0] four_state;
  choice_t choice;
  string text_value;
  bit sender_done;

  initial begin
    writer = new;
    writer.send_text("inherited");
    writer.get(text_value);
    if (text_value != "inherited") $stop;
    h = new;
    alias_handle = h.queue;
    empty_box = new;
    sent = new;
    sent.value = 41;
    if (alias_handle.try_get(n) != 0) $stop;
    if (alias_handle.try_put(sent) != 1) $stop;
    if ($test$plusargs("BAD_GET")) h.queue.get(n);
    if ($test$plusargs("BAD_PEEK")) h.queue.peek(n);
    h.queue.put(7);
    if (h.queue.try_put(8) != 0) $stop;
    if (h.queue.num() != 2 || empty_box.num() != 0) $stop;
    n = -1;
    if (alias_handle.try_get(n) >= 0 || n != -1) $stop;
    if (alias_handle.try_peek(n) >= 0 || n != -1) $stop;
    if (alias_handle.try_peek(received) <= 0 || received != sent) $stop;
    fork
      begin
        text_value = "next";
        alias_handle.put(text_value);
        sender_done = 1;
      end
      begin
        #1;
        if (sender_done || h.queue.num() != 2) $stop;
        h.queue.get(received);
        if (received != sent || received.value != 41) $stop;
        #1;
        if (!sender_done || h.queue.num() != 2) $stop;
        if (h.queue.try_get(four_state) >= 0) $stop;
        if (h.queue.try_get(choice) >= 0) $stop;
        h.queue.peek(split);
        if (split != 7) $stop;
        h.queue.get(word_value);
        if (word_value != 7) $stop;
        text_value = "";
        if (h.queue.try_get(text_value) <= 0 || text_value != "next") $stop;
      end
    join
    fork
      begin
        h.queue.get(n);
        if (n != -8) $stop;
      end
      begin
        #1;
        split = -8;
        alias_handle.put(split);
      end
    join
    if (alias_handle.num() != 0) $stop;
    $write("*-* All Finished *-*\n");
    $finish;
  end
  initial begin
    #20;
    $fatal(1, "mailbox did not unblock");
  end
`ifdef BAD_MESSAGE
  mailbox bad_m = new;
  int aggregate[2];
  initial bad_m.put(aggregate);
`endif
endmodule
