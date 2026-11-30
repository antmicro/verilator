// DESCRIPTION: Resolve resized tristate output drivers and read back their connected bits
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

module source(input bit en, output wire [2:0] narrow, unsigned_out,
              output wire signed [2:0] signed_out, output wire [2:0] floated, sensed);
  assign narrow = en ? 3'b101 : 'z;
  assign unsigned_out = en ? 3'b101 : 'z;
  assign signed_out = en ? 3'b101 : 'z;
  assign sensed = narrow;
  for (genvar i = 0; i < 3; ++i) assign floated[i] = narrow[i] === 1'bz;
endmodule

module t;
  bit en, parent_en;
  wire [3:0] bus;
  wire [2:0] floated, sensed;
  wire [4:0] unsigned_out, signed_out;
  // The actuals deliberately narrow or widen the child outputs.
  // verilator lint_off WIDTHTRUNC
  // verilator lint_off WIDTHEXPAND
  source dut(en, bus[2:1], unsigned_out, signed_out, floated, sensed);
  // verilator lint_on WIDTHEXPAND
  // verilator lint_on WIDTHTRUNC
  assign bus[1] = parent_en ? 1'b1 : 1'bz;

  initial begin
    for (int step = 0; step < 5; ++step) begin
      en = step == 2 || step == 3;
      parent_en = step == 1 || step == 2;
      #1;
      if (en) begin
        if (unsigned_out !== 5'b00101 || signed_out !== 5'b11101) $stop;
        if (floated !== 0 || sensed !== 3'b101 || bus[2:1] !== 2'b01) $stop;
      end else begin
        if (unsigned_out[4:3] !== 2'b00 || unsigned_out[2:0] !== 3'bzzz
            || signed_out !== 5'bzzzzz) $stop;
        if (parent_en ? (floated !== 3'b110 || sensed[0] !== 1'b1) : (floated !== 3'b111)) $stop;
      end
    end
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
