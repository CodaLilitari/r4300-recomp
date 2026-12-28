#!/usr/bin/env python3
"""Translate a mapped big-endian MIPS III image to C11 without a disassembler dependency."""
from __future__ import annotations

import argparse
import hashlib
import json
from pathlib import Path
import sys

sys.dont_write_bytecode = True
from vr4300.graph import Image, Program, candidates
from vr4300.emit import emit


def number(n):
    return n if isinstance(n, int) else int(n, 0)


def translate(blob, spec, out, chunk=96):
    sha256 = hashlib.sha256(blob).hexdigest()
    if spec.get("sha256", sha256) != sha256:
        raise ValueError("Unexpected input SHA-256")
    base, offset = number(spec["base"]), number(spec.get("offset", 0))
    size = number(spec.get("size", len(blob) - offset))
    roots = [number(addr) for addr in spec["roots"]]
    image = Image(blob, base, offset, size)
    tables = []
    for item in spec.get("tables", []):
        at, count = number(item["address"]), number(item["count"])
        if not image.contains(at) or count < 1 or not image.contains(at + (count - 1) * 4):
            raise ValueError("Invalid root table")
        values = [int.from_bytes(image.view[i:i+4], "big")
                  for i in range(at - base, at - base + count * 4, 4)]
        if any(not image.contains(x) for x in values):
            raise ValueError(f"Invalid root in table at {at:#x}")
        roots.extend(values)
        tables.append({"address": hex(at), "count": count})
    counts = {}
    if "scan" in spec:
        scan = spec["scan"]
        hints = candidates(image, number(scan["text_end"]), number(scan["data_at"]),
                           after_jump=scan.get("after_jump", False))
        for label, values in hints.items():
            counts[label] = len(values)
            roots.extend(values)
    program = Program(image, roots)
    sources = emit(program, out, chunk, spec.get("name", "r43"))
    report = {"sha256": sha256, "base": hex(base), "offset": hex(offset),
              "size": size, "tables": tables, "candidate_counts": counts, **program.metrics,
              "sources": [p.name for p in sources]}
    (out / "recomp.json").write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
    return report


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("input", type=Path)
    p.add_argument("--map", type=Path, required=True, help="JSON code mapping and entry list")
    p.add_argument("--out", type=Path, required=True, help="private output outside version control")
    p.add_argument("--chunk", type=int, default=96, help="basic blocks per C unit")
    args = p.parse_args()
    out = args.out.resolve()
    if any((d / ".git").exists() for d in (out, *out.parents)):
        p.error("Select a directory outside any Git checkout")
    spec = json.loads(args.map.read_bytes())
    report = translate(args.input.read_bytes(), spec, out, args.chunk)
    print(f"{report['blocks']} blocks, {report['words']} distinct instructions, "
          f"{len(report['unknown'])} unknown, {len(report['sources'])} translation units")


if __name__ == "__main__":
    try:
        main()
    except (OSError, KeyError, ValueError) as error:
        sys.exit(f"r4300-recomp: {error}")
