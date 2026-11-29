// DESCRIPTION: Verilator: Strength reduction across bidirectional switches
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0
module bridge(inout wire p, q, input bit en, value);
  assign (supply1,supply0) p = en ? value : 1'bz;
  tran (p,q);
endmodule

module drive(output wire p, output wire sample, output wire unrelated,
             input bit en, value, independent);
  assign (supply1,supply0) p = en ? value : 1'bz;
  assign sample = p;
  assign unrelated = independent;
endmodule

module variable_source(output logic p, input bit value);
  always_comb p = value;
endmodule

module t;
  bit out_en, out_value, remote, independent;
  wire out_pin, remote_pin, sample, unrelated;
  drive probe(out_pin, sample, unrelated, out_en, out_value, independent);
  assign (supply1,supply0) remote_pin = remote ? 1'b1 : 1'bz;
  tran (out_pin, remote_pin);

  wire var_pin, opposite;
  variable_source source_inst(var_pin, independent);
  assign (supply1,supply0) var_pin = out_en ? 1'b0 : 1'bz;
  assign (supply1,supply0) opposite = remote ? 1'b1 : 1'bz;
  tran (var_pin, opposite);

  bit en, value, ext_en, ext_value, other_en;
  wire a, b, x, y;
  bridge first(a,b,en,value);
  bridge other(x,y,other_en,1'b1);
  assign (supply1,supply0) b = ext_en ? ext_value : 1'bz;
  task automatic check(input logic left, right, other_value);
    if (a !== left || b !== right || first.p !== left || first.q !== right)
      $fatal(1,"expected %b%b got %b%b%b%b",left,right,a,b,first.p,first.q);
    if (x !== other_value || y !== other_value
        || other.p !== other_value || other.q !== other_value)
      $fatal(1,"other expected %b got %b%b%b%b",other_value,x,y,other.p,other.q);
  endtask
  initial begin
    #1; if (a !== 1'bz || first.q !== 1'bz || x !== 1'bz) $fatal(1,"idle");
    en=1; value=1; other_en=1;
    #1; check(1,1,1);
    ext_en=1;
    #1; check(1,0,1);
    value=0; ext_value=1;
    #1; check(0,1,1);
    en=0;
    #1; check(1,1,1);
    ext_en=0; other_en=0;
    #1; if (a !== 1'bz || b !== 1'bz || first.p !== 1'bz || first.q !== 1'bz
           || x !== 1'bz || y !== 1'bz || other.q !== 1'bz) $fatal(1,"release");
    out_en=1; out_value=0; remote=1;
    #1; if (out_pin !== 0 || remote_pin !== 1 || probe.p !== 0 || sample !== 0 || unrelated !== 0) $stop;
    out_en=0; independent=1;
    #1; if (out_pin !== 1 || remote_pin !== 1 || probe.p !== 1 || sample !== 1 || unrelated !== 1) $stop;
    out_en=1;
    #1; if (source_inst.p !== 1 || var_pin !== 0 || opposite !== 1) $stop;
    out_en=0; remote=0; independent=0;
    #1; if (out_pin !== 1'bz || probe.p !== 1'bz || sample !== 1'bz || unrelated !== 0) $stop;
    $display("*-* All Finished *-*"); $finish;
  end
endmodule
