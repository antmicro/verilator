// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0
class worker;
  int count[8];
  bit quit;
  function void maybe_finish();
    if (quit) $finish;
  endfunction
  virtual task record(int index);
    count[index]++;
  endtask
  function void launch(int index);
    fork
      begin
        int n;
        #1;  // All three calls are active on the same object.
        maybe_finish();
        n = index;
        repeat (2) begin
          maybe_finish();
          n += count[index+1];
        end
        record(n);
      end
    join_none
  endfunction
endclass
module t;
  worker w;
  initial begin
    w = new;
    w.launch(0);
    w.launch(2);
    w.launch(4);
    #3;
    if (w.count[0] != 1 || w.count[2] != 1 || w.count[4] != 1)
      $fatal(1, "Expected one invocation per index, got %0d %0d %0d",
             w.count[0], w.count[2], w.count[4]);
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
