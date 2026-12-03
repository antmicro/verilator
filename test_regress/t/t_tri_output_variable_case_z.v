// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

module child #(parameter bit AllowZ = 0)
   (input bit data, sample, release_value, output logic stored, output wire high_z);
  if (AllowZ) begin : gen_z
    always @(posedge sample) stored <= release_value ? 1'bz : data;
  end else begin : gen_data
    always @(posedge sample) stored <= data;
  end
  assign high_z = stored === 1'bz;
endmodule

module middle(input bit data, sample, release_value, output wire [1:0] value, high_z);
  child c_data(.data, .sample, .release_value, .stored(value[0]), .high_z(high_z[0]));
  child #(1) c_z(.data, .sample, .release_value, .stored(value[1]), .high_z(high_z[1]));
  pulldown(value[0]);
  pulldown(value[1]);
endmodule

module t;
  bit data, sample, release_value;
  wire [1:0] value, high_z;
  middle m(.*);

  task automatic check(input bit d, released);
    data = d;
    release_value = released;
    #1;
    sample = 1;
    #1;
    if (high_z !== {released, 1'b0} || value !== {released ? 1'b0 : d, d})
      $fatal(1, "data %b release %b: child saw Z %b, parent read %b", d, released, high_z, value);
    sample = 0;
  endtask

  initial begin
    check(0, 0);
    check(1, 0);
    check(1, 1);
    check(0, 0);
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
