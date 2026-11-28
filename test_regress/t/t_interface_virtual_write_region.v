// DESCRIPTION: Verilator: Verilog Test module
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 Wilson Snyder
// SPDX-License-Identifier: CC0-1.0

interface channel;
  bit pulse;
  function void flip();
    pulse = !pulse;
  endfunction
endinterface

class writer;
  virtual function void write(); endfunction
endclass

class channel_writer extends writer;
  virtual channel port;
  function new(virtual channel port);
    this.port = port;
  endfunction
  function void update(int depth);
    if (depth == 0) port.pulse = !port.pulse;
    else step(depth - 1);
  endfunction
  function void step(int depth);
    update(depth);
  endfunction
  virtual function void write();
    update(3);
  endfunction
endclass

module t;
  channel a(), b();
  virtual channel port;
  channel_writer concrete;
  writer base;
  bit [3:0] go;
  bit static_done, virtual_done, nested_done, method_done;
  int mode, seen_a, seen_b;

  function automatic bit committed();
    case (mode)
      0: return static_done;
      1: return virtual_done;
      2: return nested_done;
      default: return method_done;
    endcase
  endfunction

  always @(a.pulse) begin
    if (committed()) $fatal(1, "A triggered after NBA");
    ++seen_a;
  end
  always @(b.pulse) begin
    if (committed()) $fatal(1, "B triggered after NBA");
    ++seen_b;
  end
  always @(posedge go[0]) begin
    a.pulse = !a.pulse;
    static_done <= 1;
  end
  always @(posedge go[1]) begin
    port.pulse = !port.pulse;
    virtual_done <= 1;
  end
  always @(posedge go[2]) begin
    base.write();
    nested_done <= 1;
  end
  always @(posedge go[3]) begin
    port.flip();
    method_done <= 1;
  end
  initial begin
    port = b;
    concrete = new(a);
    base = concrete;
    for (mode = 0; mode < 4; ++mode) begin
      #1 go[mode] = 1;
      #1 go[mode] = 0;
      if (!committed() || seen_a != (mode >= 2 ? 2 : 1) ||
          seen_b != (mode == 3 ? 2 : mode >= 1 ? 1 : 0)) $fatal(1, "Missing or extra event");
    end
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
