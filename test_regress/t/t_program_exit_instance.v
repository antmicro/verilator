// DESCRIPTION: Verilator: Program-instance termination follows the originating thread
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

package state_pkg;
  int exited = 0, module_continued = 0, survivors = 0, after_exit = 0, starts = 0;
  class Observer;
    virtual function process current_thread();
      return process::self();
    endfunction
  endclass
  class Exiter;
    virtual function int leaf();
      $exit;
      return 23;
    endfunction
    virtual function int invoke();
      return leaf() + 1;
    endfunction
  endclass
  function automatic int value_after_exit();
    $exit;
    return 17;
  endfunction
  task automatic request_exit();
    $exit;
  endtask
endpackage

program probe(input bit early);
  initial begin
    ++state_pkg::starts;
    if (early) begin
      fork
        begin
          automatic state_pkg::Exiter exiter = new;
          #2;
          ++state_pkg::exited;
          void'(exiter.invoke());
          ++state_pkg::after_exit;
        end
        begin
          #3;
          $fatal(1, "Sibling of the exiting descendant survived");
        end
      join_none
    end
  end
  initial begin
    #5;
    if (early) $fatal(1, "Another initial in the exiting program survived");
    ++state_pkg::survivors;
  end
endprogram

module t;
  probe first_inst(1'b1);
  probe second_inst(1'b0);
  initial begin
    fork
      begin
        #1;
        state_pkg::request_exit();
        if (state_pkg::value_after_exit() != 17) $fatal(1, "Module function did not return");
        ++state_pkg::module_continued;
      end
    join
    ++state_pkg::module_continued;
  end
  initial #10 $fatal(1, "All program initials ended");
  final begin
    automatic state_pkg::Observer observer = new;
    automatic state_pkg::Exiter exiter = new;
    automatic process q = observer.current_thread();
    if (q == null || q != process::self()) $fatal(1, "Unrelated final process");
    if (exiter.invoke() != 24) $fatal(1, "Module final did not return");
    if ($time != 5 || state_pkg::starts != 2 || state_pkg::exited != 1
        || state_pkg::module_continued != 2 || state_pkg::survivors != 1
        || state_pkg::after_exit != 0)
      $fatal(1, "t=%0t starts=%0d exits=%0d module=%0d survivors=%0d after=%0d", $time,
             state_pkg::starts, state_pkg::exited, state_pkg::module_continued,
             state_pkg::survivors, state_pkg::after_exit);
    $display("*-* All Finished *-*");
  end
endmodule
