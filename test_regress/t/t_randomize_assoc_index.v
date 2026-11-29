// DESCRIPTION: Verilator: Verilog Test module
//
// This file ONLY is placed under the Creative Commons Public Domain
// SPDX-FileCopyrightText: 2026 Antmicro
// SPDX-License-Identifier: CC0-1.0

typedef bit signed [4:0] SmallKey;
typedef bit signed [94:0] WideKey;
typedef bit [82:0] Word;
localparam WideKey WK = 95'h4377_99aa_bbcc_0000_0000_001f;
localparam Word WD = 83'h32123_678a_abcd_cafe_4432;
localparam Word TARGET = 83'h5b23a_ab32_beef_9988_a367;

class Packet;
  rand SmallKey k;
  rand bit [12:0] a[SmallKey];
  rand WideKey w;
  rand Word data[WideKey];
  bit [12:0] frozen[SmallKey];

  function void run();
    SmallKey missing = 12;
    if (randomize() with { k == 0; a[local::missing] == 0; } != 1 || a.exists(missing)) $stop;
    k = missing;
    k.rand_mode(0);
    if (randomize() with {a[k] == 0;} != 1 || a.exists(k)) $stop;
    k.rand_mode(1);
    a = '{default: 17};
    a[-7] = 9;
    a[5] = 10;
    if (randomize() with { a[local::missing] == 17; } != 1 || a.exists(missing)) $stop;
    if (randomize() with {k == -7; a[k] == 99;} != 1) $stop;
    if (k != -7 || a[-7] != 99 || a.num() != 2) $stop;
    if (randomize() with {k == -4; a[k] == 99;} != 0 || a.exists(-4)) $stop;
    a[-7] = 31;
    a[5] = 55;
    a.rand_mode(0);
    if (randomize() with {a[k] == 55;} != 1 || k != 5) $stop;
    if (randomize() with {a[k] == 31;} != 1 || k != -7) $stop;
    if (randomize() with {k == -4; a[k] == 17;} != 1 || a.exists(-4)) $stop;
    if (randomize() with {k == -4; a[k] == 99;} != 0) $stop;
    frozen = '{default: 14};
    frozen[-6] = 903;
    if (randomize() with {frozen[k] == 903;} != 1 || k != -6 || frozen.num() != 1) $stop;
    data = '{default: WD};
    data[WK] = 0;
    w = 3;
    if (randomize() with {w == WK; data[w] == TARGET;} != 1) $stop;
    if (data[WK] != TARGET || w != WK || data.num() != 1) $stop;
    w.rand_mode(0);
    if (randomize() with {data[w] == WD;} != 1 || data[WK] != WD || w != WK) $stop;
    w.rand_mode(1);
    if (randomize() with {w == 12; data[w] != WD;} != 0 || data.exists(12)) $stop;
    data.delete();
    if (randomize() with {data[w] == WD;} != 1 || data.num() != 0) $stop;
    if (randomize() with {data[w] != WD;} != 0 || data.num() != 0) $stop;
  endfunction
endclass

typedef bit signed [4:0] Key;
typedef bit [9:0] Val;
typedef Val Row[Key];
class MatrixPacket;
  rand Key x, y;
  rand Row m[Key];

  function void run();
    Row r;
    r = '{default: 17};
    r[2] = 280;
    m = '{default: r};
    m[-5] = '{default: 19};
    m[-5][3] = 33;
    m[7][2] = 71;
    if (randomize() with {m[8][2] != 280;} != 0 || m.exists(8)) $stop;
    if (randomize() with {m[8][4] != 17;} != 0 || m.exists(8)) $stop;
    if (randomize() with {m[-5][4] != 19;} != 0) $stop;
    if (randomize() with {m[-5][3] == 34;} != 1 || m[-5][3] != 34) $stop;
    x = 7; y = 2;
    if (randomize() with {x == -5; y == 3; m[x][y] == 101;} != 1
        || m[-5][3] != 101 || m.num() != 2 || m[-5].num() != 1) $stop;
    if (randomize() with {x == -5; y == 6; m[x][y] != 19;} != 0) $stop;
    if (randomize() with {x == 8; y == 2; m[x][y] == 280;} != 1 || m.exists(8)) $stop;
    if (randomize() with {x == 8; y == 4; m[x][y] != 17;} != 0) $stop;
  endfunction
endclass
typedef struct {
  rand Word value;
} Leaf;

typedef struct {
  rand Leaf item;
  rand bit [15:0] stamp;
} Entry;

class FieldPacket;
  rand WideKey key;
  rand Entry records[WideKey];
  Entry fixed_records[WideKey];
  rand SmallKey row;
  rand Entry grid[SmallKey][WideKey];

  function void run();
    WideKey state_key = WK;
    if (randomize() with {records[local::state_key].stamp == 0;} != 1 || records.num() != 0) $stop;
    records = '{default: '{item: '{value: WD}, stamp: 16'd4}};
    records[WK] = '{item: '{value: 83'd7}, stamp: 16'd9};
    key = 0;
    if (randomize() with {records[local::state_key].stamp == 71;} != 1
        || records[WK].stamp != 71) $stop;
    state_key = 12;
    if (randomize() with {records[local::state_key].item.value == WD;} != 1
        || records.exists(state_key)) $stop;
    if (randomize() with {records[local::state_key].stamp != 4;} != 0) $stop;
    if (randomize() with {key == WK; records[key].item.value == TARGET;} != 1
        || records[WK].item.value != TARGET || records.num() != 1) $stop;
    if (randomize() with {key == 12; records[key].item.value != WD;} != 0) $stop;
    records[WK].stamp = 35;
    records.rand_mode(0);
    if (randomize() with {records[key].stamp == 35;} != 1 || key != WK) $stop;
    fixed_records = '{default: '{item: '{value: WD}, stamp: 16'd4}};
    fixed_records[WK] = '{item: '{value: TARGET}, stamp: 16'd9};
    if (randomize() with {fixed_records[key].item.value == TARGET;} != 1 || key != WK) $stop;
    grid[-6][WK] = '{item: '{value: WD}, stamp: 16'd4};
    grid[3][12] = '{item: '{value: TARGET}, stamp: 16'd9};
    // A concrete inner key can be absent in an unselected candidate row.
    state_key = WK;
    if (randomize() with {row == -6; grid[row][local::state_key].stamp == 77;} != 1
        || grid[-6][WK].stamp != 77) $stop;
    if (randomize() with {key == 12; grid[3][key].item.value == WD;} != 1
        || grid[3][12].item.value != WD || grid.num() != 2 || grid[3].num() != 1) $stop;
    records.delete();
    if (randomize() with {records[key].item.value == WD;} != 1 || records.num() != 0) $stop;
  endfunction
endclass

module t;
  initial begin
    FieldPacket f;
    Packet p;
    MatrixPacket m;
    f = new;
    f.run();
    m = new;
    m.run();
    p = new;
    p.run();
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
