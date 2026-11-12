// DESCRIPTION: Verilator: Scope randomization of unpacked struct members
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

module t;
  typedef struct {
    bit [5:0] io_delay;
    bit [5:0] main_delay;
  } delays_t;
  typedef enum bit [3:0] {First = 2, Second = 9} choice_t;
  typedef struct {
    rand bit [15:0] data;
    rand choice_t choice;
    bit [15:0] tag;
  } entry_t;
  typedef struct {
    rand entry_t entries[2];
    rand bit [11:0] counter;
    delays_t state;
  } packet_t;

  class holder;
    packet_t packet;
    entry_t dynamic_entries[];
  endclass

  initial begin
    holder first, other;
    int slot;
    delays_t delays;
    entry_t constrained;
    packet_t packet;
    bit [1:0] saw_data, saw_first, saw_second;
    bit saw_counter;
    delays = '{13, 27};
    packet.state = delays;
    foreach (packet.entries[i]) packet.entries[i].tag = 16'(123 + i);
    repeat (64) begin
      if (std::randomize(delays, packet) != 1) $stop;
      if (delays.io_delay != 13 || delays.main_delay != 27 || packet.state != delays) $stop;
      saw_counter |= packet.counter != 0;
      foreach (packet.entries[i]) begin
        if (packet.entries[i].tag != 16'(123 + i)) $stop;
        saw_data[i] |= packet.entries[i].data != 0;
        case (packet.entries[i].choice)
          First: saw_first[i] = 1;
          Second: saw_second[i] = 1;
          default: $stop;
        endcase
      end
    end
    if (!saw_counter || !(&saw_data) || !(&saw_first) || !(&saw_second)) $stop;
    constrained.tag = 5;
    if (std::randomize(constrained) with {
      constrained.data == 9;
      constrained.tag == 5;
    } != 1) $stop;
    if (constrained.data != 9 || constrained.tag != 5) $stop;
    if (std::randomize(constrained) with { constrained.tag == 3; } != 0) $stop;
    if (constrained.tag != 5 || constrained.data != 9) $stop;
    slot = 1;
    first = new;
    other = new;
    first.packet.entries[0].tag = 11;
    other.packet.entries[1].tag = 23;
    if (std::randomize(first.packet.entries[slot].tag) with {
      first.packet.entries[slot].tag == other.packet.entries[1].tag + first.packet.entries[0].tag;
    } != 1) $stop;
    if (first.packet.entries[1].tag != 34 || first.packet.entries[0].tag != 11
        || other.packet.entries[1].tag != 23) $stop;
    first.dynamic_entries = new[2];
    if (std::randomize(first.dynamic_entries[slot].tag) with {
      first.dynamic_entries[slot].tag == 37;
    } != 1) $stop;
    if (first.dynamic_entries[slot].tag != 37) $stop;
    if (std::randomize(first.dynamic_entries[slot - 1].tag) with {
      first.dynamic_entries[slot - 1].tag == first.dynamic_entries[slot].tag + 1;
    } != 1) $stop;
    if (first.dynamic_entries[0].tag != 38 || first.dynamic_entries[1].tag != 37) $stop;
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
