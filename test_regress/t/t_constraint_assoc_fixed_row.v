// DESCRIPTION: Verilator: Solve associative keys with fixed array rows
//
// This file ONLY is placed under the Creative Commons Public Domain.
// SPDX-FileCopyrightText: 2026 The Verilator Authors
// SPDX-License-Identifier: CC0-1.0

typedef enum bit [3:0] {Data = 0, Info = 1, Extra = 2, Last = 4} part_t;
typedef struct {
  rand part_t part;
  rand bit [15:0] addr;
} request_t;

class Config;
  bit [2:0] prefix[part_t][4];
  int target;
endclass

class Request;
  Config cfg;
  rand request_t req;
  rand bit [1:0] col;
  bit [2:0] desired;
  constraint valid {
    solve req.part before req.addr;
    cfg.prefix[req.part][cfg.target] == desired;
    req.addr[14:12] == cfg.prefix[req.part][cfg.target];
    col == cfg.target[1:0];
    req.addr[2:0] == cfg.prefix[req.part][col];
  }
endclass

module t;
  initial begin
    Config cfg;
    Request r;
    part_t key;
    cfg = new;
    r = new;
    r.cfg = cfg;
    for (int k = 0; k < 4; k++) begin
      cfg.prefix[Data][k] = 3'(k + 1);
      cfg.prefix[Info][k] = 3'(k + 2);
      cfg.prefix[Extra][k] = 3'(k + 3);
      cfg.prefix[Last][k] = 3'(k + 4);
    end
    key = Data;
    repeat (4) begin
      for (int i = 0; i < 4; i++) begin
        cfg.target = i;
        r.desired = cfg.prefix[key][i];
        if (r.randomize() != 1) $stop;
        if (r.req.part != key || r.req.addr[14:12] != r.desired) $stop;
        if (r.req.addr[2:0] != r.desired || r.col != i[1:0]) $stop;
      end
      key = key.next();
    end
    cfg.prefix.delete(Info);
    r.desired = 0;
    if (r.randomize() != 1) $stop;
    if (r.req.part != Info || r.req.addr[14:12] != 0 || r.req.addr[2:0] != 0) $stop;
    if (cfg.prefix.num() != 3) $stop;
    $display("*-* All Finished *-*");
    $finish;
  end
endmodule
