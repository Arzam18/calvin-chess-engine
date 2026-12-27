#!/usr/bin/env python3
"""Compare Calvin Java and native UCI search under identical limits and FENs.

Examples:
  python3 calvin/compare-depth.py \
    --reference 'java --add-modules jdk.incubator.vector -jar calvin.jar' \
    --native './calvin' --hash 16 --threads 1 --depth 10 --movetime 1000

The real Calvin NNUE must be available to both engines. Do not compare a native
build made with a synthetic/zero network against the original Java engine.
"""
from __future__ import annotations

import argparse
import csv
import json
import queue
import shlex
import subprocess
import sys
import threading
import time
from dataclasses import asdict, dataclass
from pathlib import Path
from typing import Iterable

STARTPOS = "startpos"
POSITIONS = [
    ("startpos", STARTPOS),
    ("kiwipete", "r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R3K2R w KQkq - 0 1"),
    ("ep-endgame", "8/2p5/3p4/1P1Pp2k/8/4K3/8/8 w - e6 0 1"),
    ("promotion-castling", "r3k2r/P6P/8/8/8/8/p6p/R3K2R w KQkq - 0 1"),
    ("rook-endgame", "r3k2r/8/8/8/8/8/8/R3K2R w KQkq - 0 1"),
]

@dataclass
class Result:
    engine: str
    position: str
    mode: str
    target: int
    depth: int = 0
    seldepth: int = 0
    nodes: int = 0
    nps: int = 0
    time_ms: int = 0
    score_type: str = ""
    score: int = 0
    bestmove: str = ""
    pv: str = ""

class UciProcess:
    def __init__(self, name: str, command: str, options: dict[str, str], timeout: float):
        self.name = name
        self.command = shlex.split(command)
        self.timeout = timeout
        if not self.command:
            raise ValueError(f"Empty command for {name}")
        self.proc = subprocess.Popen(
            self.command, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
            stderr=None, text=True, bufsize=1,
        )
        self.lines: queue.Queue[str] = queue.Queue()
        self.reader = threading.Thread(target=self._read_stdout, daemon=True)
        self.reader.start()
        self.send("uci")
        self.wait_for(lambda s: s == "uciok")
        for opt, value in options.items():
            self.send(f"setoption name {opt} value {value}")
        self.send("isready")
        self.wait_for(lambda s: s == "readyok")

    def _read_stdout(self) -> None:
        assert self.proc.stdout
        for line in self.proc.stdout:
            self.lines.put(line.rstrip("\r\n"))

    def send(self, line: str) -> None:
        if self.proc.poll() is not None:
            raise RuntimeError(f"{self.name} exited with code {self.proc.returncode}")
        assert self.proc.stdin
        self.proc.stdin.write(line + "\n")
        self.proc.stdin.flush()

    def wait_for(self, predicate, timeout: float | None = None) -> list[str]:
        deadline = time.monotonic() + (self.timeout if timeout is None else timeout)
        lines: list[str] = []
        while time.monotonic() < deadline:
            try:
                line = self.lines.get(timeout=min(0.2, max(0.01, deadline - time.monotonic())))
            except queue.Empty:
                if self.proc.poll() is not None:
                    raise RuntimeError(f"{self.name} exited while waiting; output={lines[-20:]}")
                continue
            lines.append(line)
            if predicate(line):
                return lines
        raise TimeoutError(f"Timed out waiting for {self.name}; last output={lines[-20:]}")

    def search(self, position: str, mode: str, target: int) -> Result:
        self.send("ucinewgame")
        self.send("isready")
        self.wait_for(lambda s: s == "readyok")
        self.send(f"position {position}" if position == STARTPOS else f"position fen {position}")
        self.send(f"go depth {target}" if mode == "depth" else
                  f"go movetime {target}" if mode == "movetime" else f"go nodes {target}")
        output = self.wait_for(lambda s: s.startswith("bestmove "), timeout=max(self.timeout, target / 1000 + 15 if mode == "movetime" else self.timeout))
        infos = [parse_info(line) for line in output if line.startswith("info ")]
        infos = [x for x in infos if x]
        last = infos[-1] if infos else {}
        best = next((line.split()[1] for line in reversed(output) if line.startswith("bestmove ")), "")
        return Result(
            engine=self.name, position="custom" if position != STARTPOS and position not in [p[1] for p in POSITIONS] else next((n for n, f in POSITIONS if f == position), "custom"),
            mode=mode, target=target, depth=int(last.get("depth", 0)),
            seldepth=int(last.get("seldepth", 0)), nodes=int(last.get("nodes", 0)),
            nps=int(last.get("nps", 0)), time_ms=int(last.get("time", 0)),
            score_type=str(last.get("score_type", "")), score=int(last.get("score", 0)),
            bestmove=best, pv=" ".join(last.get("pv", [])),
        )

    def close(self) -> None:
        if self.proc.poll() is None:
            try:
                self.send("quit")
                self.proc.wait(timeout=3)
            except Exception:
                self.proc.kill()
                self.proc.wait(timeout=3)

def parse_info(line: str) -> dict | None:
    t = line.split()
    out: dict = {}
    i = 1
    while i < len(t):
        token = t[i]
        if token in ("depth", "seldepth", "nodes", "nps", "time", "hashfull") and i + 1 < len(t):
            try: out[token] = int(t[i + 1])
            except ValueError: pass
            i += 2
        elif token == "score" and i + 2 < len(t):
            out["score_type"] = t[i + 1]
            try: out["score"] = int(t[i + 2])
            except ValueError: pass
            i += 3
        elif token == "pv":
            out["pv"] = t[i + 1:]
            break
        else:
            i += 1
    return out if out else None

def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--reference", required=True, help="Java Calvin UCI command, quoted as one argument")
    ap.add_argument("--native", required=True, help="Native Calvin UCI command, quoted as one argument")
    ap.add_argument("--hash", type=int, default=16)
    ap.add_argument("--threads", type=int, default=1)
    ap.add_argument("--depth", type=int, default=10, help="Fixed-depth test target")
    ap.add_argument("--movetime", type=int, default=1000, help="Fixed-movetime test target in ms")
    ap.add_argument("--nodes", type=int, default=0, help="Optional fixed-node test target")
    ap.add_argument("--repeat", type=int, default=1)
    ap.add_argument("--warmup-depth", type=int, default=18, help="Warm-up target depth (0 disables)")
    ap.add_argument("--warmup-runs", type=int, default=1, help="Warm-up searches per engine before measurements")
    ap.add_argument("--warmup-fen", default="r3k2r/ppp2ppp/2n1bn2/3pp3/3PP3/2N1BN2/PPP2PPP/R3K2R w KQkq - 0 1",
                    help="Separate warm-up FEN so measured positions do not inherit warm-up TT entries")
    ap.add_argument("--timeout", type=float, default=180.0)
    ap.add_argument("--fen", action="append", default=[], help="Additional FEN to include")
    ap.add_argument("--csv", default="calvin-depth-comparison.csv")
    args = ap.parse_args()

    positions = POSITIONS + [(f"custom-{i+1}", f) for i, f in enumerate(args.fen)]
    options = {"Hash": str(args.hash), "Threads": str(args.threads)}
    engines: list[UciProcess] = []
    results: list[Result] = []
    try:
        engines = [
            UciProcess("Java", args.reference, options, args.timeout),
            UciProcess("C++", args.native, options, args.timeout),
        ]
        if args.warmup_depth > 0 and args.warmup_runs > 0:
            print(f"Warm-up: both engines search a separate FEN to target depth {args.warmup_depth} "
                  f"for {args.warmup_runs} run(s); results excluded")
            for engine in engines:
                for warm_index in range(args.warmup_runs):
                    warm = engine.search(args.warmup_fen, "depth", args.warmup_depth)
                    print(f"  {engine.name} warm-up {warm_index+1}: depth={warm.depth} "
                          f"nodes={warm.nodes} nps={warm.nps}")
        tests = [("depth", args.depth), ("movetime", args.movetime)]
        if args.nodes > 0:
            tests.append(("nodes", args.nodes))
        for round_index in range(args.repeat):
            # Alternate which engine goes first to reduce systematic warm-up bias.
            order = engines if round_index % 2 == 0 else list(reversed(engines))
            for name, fen in positions:
                for mode, target in tests:
                    for engine in order:
                        result = engine.search(fen, mode, target)
                        result.position = name
                        results.append(result)
                        print(f"{name:18s} {mode:8s} {target:6d} {result.engine:6s} "
                              f"depth={result.depth:2d} nodes={result.nodes:10d} "
                              f"nps={result.nps:9d} time={result.time_ms:6d} "
                              f"best={result.bestmove}")
    finally:
        for engine in engines:
            engine.close()

    rows = [asdict(result) for result in results]
    if args.csv:
        with open(args.csv, "w", newline="", encoding="utf-8") as f:
            writer = csv.DictWriter(f, fieldnames=list(rows[0]) if rows else list(Result.__dataclass_fields__))
            writer.writeheader()
            writer.writerows(rows)
        print(f"Wrote {args.csv}")
    print(json.dumps(rows, indent=2))
    return 0

if __name__ == "__main__":
    raise SystemExit(main())
