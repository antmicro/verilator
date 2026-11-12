// DESCRIPTION: Verilator: Resolve signed constants at their declared width in instance paths
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

module target(input wire [3:0] id);
  function automatic int value();
    return int'(id);
  endfunction
endmodule

module reader #(parameter bit Enable = 1) (output int observed[5]);
  if (Enable) begin : read_selected
    initial begin
      #1;
      observed[0] = selected[-1].value();
      observed[1] = selected[65'sd1].value();
      observed[2] = selected[-65'sd1].value();
      observed[3] = selected[64'sd2].value();
      observed[4] = selected[-96'sd2].value();
    end
  end
endmodule

module t;
  target selected[2:-2](.id(20'h65432));
  int observed[5];
  reader check(.observed(observed));
  initial begin
    #2;
    if (observed[0] != 3 || observed[1] != 5 || observed[2] != 3
        || observed[3] != 6 || observed[4] != 2) $stop;
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
