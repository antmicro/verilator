// DESCRIPTION: Verilator: Verilog Test module
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 Wilson Snyder
// SPDX-License-Identifier: CC0-1.0

module t;
  string fmt;
  string result;

  initial begin
    result = $sformatf("%s%s%s", "", "middle", "");
    if (result != "middle") $stop;

    if (!$value$plusargs("fmt=%s", fmt)) fmt = "[%s]%s[%0s]";
    result = $sformatf(fmt, "", "middle", "\000");
    if (result != "[]middle[]") $stop;

    if (!$value$plusargs("numfmt=%s", fmt)) fmt = "%h %0d";
    result = $sformatf(fmt, "", "");
    if (result != "00 0") $stop;

    begin
      bit [32:0] packed_value;
      byte zero_byte;
      if (!$value$plusargs("char=%h", packed_value)) packed_value = 33'h41;
      if (!$value$plusargs("zero=%h", zero_byte)) zero_byte = 0;
      if (!$value$plusargs("widefmt=%s", fmt)) fmt = "[%s][%0s][%2s][%-3s]";
      // Both folded and runtime conversions suppress the leading zero bytes before padding.
      result = $sformatf("[%s][%0s][%2s][%-3s]", 33'h41, 33'h41, 33'h41, 33'h41);
      if (result != "[A][A][ A][A  ]") $stop;
      result = $sformatf(fmt, packed_value, packed_value, packed_value, packed_value);
      if (result != "[A][A][ A][A  ]") $stop;
      result = $sformatf(fmt, zero_byte, zero_byte, zero_byte, zero_byte);
      if (result != "[][][  ][   ]") $stop;
      result = $sformatf(fmt, 33'b0, 33'b0, 33'b0, 33'b0);
      if (result != "[][][  ][   ]") $stop;
      result = $sformatf("[%0s][%s][%2s]", 33'b0, 33'h2041, 33'h414243);
      if (result != "[][ A][ABC]") $stop;
    end

    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
