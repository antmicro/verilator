// DESCRIPTION: Verilator: Verilog Test module
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 Antmicro
// SPDX-License-Identifier: CC0-1.0

class event_pair;
  event first, second;

  function automatic event allocate();
    event fresh;
    return fresh;
  endfunction

  function new;
    first = allocate();
    second = allocate();
  endfunction

  task check;
    bit saw_first, saw_second;
    fork
      begin @first; saw_first = 1; end
      begin @second; saw_second = 1; end
      begin
        #1 ->second;
        #1 if (saw_first || !saw_second) $stop;
        ->first;
        #1 if (!saw_first) $stop;
      end
    join
  endtask
endclass

class event_source;
  virtual function event select_event(bit use_saved, event saved);
    if (use_saved) return saved;
    // The automatic return variable supplies a fresh event on this path.
  endfunction
endclass

class forwarding_source extends event_source;
  function event select_event(bit use_saved, event saved);
    return super.select_event(use_saved, saved);
  endfunction
endclass

class event_client;
  task check(event_source source);
    event saved;
    event handles[3];
    bit [2:0] seen;
    foreach (handles[i]) handles[i] = source.select_event(i == 2, saved);
    fork
      begin @handles[0]; seen[0] = 1; end
      begin @handles[1]; seen[1] = 1; end
      begin @handles[2]; seen[2] = 1; end
      begin
        #1 ->saved;
        #1 if (seen != 3'b100) $stop;
        ->handles[0];
        #1 if (seen != 3'b101) $stop;
        ->handles[1];
        #1 if (seen != 3'b111) $stop;
      end
    join
  endtask
endclass

module t;
  initial begin
    automatic event_pair pair = new;
    automatic forwarding_source source = new;
    automatic event_client client = new;
    pair.check();
    client.check(source);
    $write("*-* All Finished *-*\n");
    $finish;
  end
endmodule
