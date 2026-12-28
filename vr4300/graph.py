"""Reachability over explicitly mapped code. A delay slot can be a target itself."""
from __future__ import annotations

from collections import Counter, deque
from dataclasses import dataclass
import struct
from .decode import BRANCH, DELAYED, LINK, TERMINAL, Insn, decode


@dataclass(slots=True)
class Block:
    start: int
    insns: list[Insn]
    slot: Insn | None


class Image:
    def __init__(self, blob, base, offset=0, size=None):
        size = len(blob) - offset if size is None else size
        if (offset < 0 or size <= 0 or size % 4 or base % 4 or base < 0 or
                base + size > 2**32 or offset + size > len(blob)):
            raise ValueError("Invalid code range")
        self.base, self.limit = base, base + size
        self.view = memoryview(blob)[offset:offset + size]

    def contains(self, pc):
        return not pc % 4 and self.base <= pc < self.limit

    def fetch(self, pc):
        return decode(pc, struct.unpack_from(">I", self.view, pc - self.base)[0])


def candidates(image, text_end, data_at, after_jump=False):
    """Optional conservative hints for a linker layout with contiguous text.

    These are block candidates, not an assertion that each one is a function.
    Do not treat microcode between the two ranges as CPU code.
    """
    if not (image.base < text_end <= data_at <= image.limit) or (text_end | data_at) & 3:
        raise ValueError("Invalid text/data limits")
    hints = {k: set() for k in ("stack", "call", "address", "pointer", "after_jump")}

    def add(kind, target):
        if image.base <= target < text_end and not target % 4:
            hints[kind].add(target)

    upper = {}
    for pc in range(image.base, text_end, 4):
        x = image.fetch(pc)
        if x.op == "jal":
            add("call", x.target)
        if after_jump and (x.op == "j" or (x.op == "jr" and x.rs == 31)):
            add("after_jump", pc + 8)
        if x.op == "addiu" and x.rs == x.rt == 29 and x.imm < 0 and not x.imm % 8:
            add("stack", pc)
        if x.op == "lui" and x.rt:
            upper[x.rt] = (pc, x.uimm << 16)
        if x.op in ("addiu", "ori") and x.rs in upper:
            site, high = upper[x.rs]
            if pc - site <= 32:
                add("address", high + (x.imm if x.op == "addiu" else x.uimm))
    for (value,) in struct.iter_unpack(">I", image.view[data_at - image.base:]):
        add("pointer", value)
    return hints


class Program:
    """Only discover direct destinations and fallthroughs. Caller supplies indirect roots."""
    def __init__(self, image, roots):
        self.roots = sorted(set(roots))
        if not roots or any(not image.contains(pc) for pc in self.roots):
            raise ValueError("Missing root or entry outside the specified image")
        heads, todo = set(self.roots), deque(self.roots)
        code, slots = {}, {}
        calls, indirect, outside = set(), set(), set()

        def edge(pc):
            if not image.contains(pc):
                outside.add(pc)
            elif pc not in heads:
                heads.add(pc)
                todo.append(pc)

        while todo:
            pc = todo.popleft()
            while image.contains(pc) and pc not in code:
                x = code[pc] = image.fetch(pc)
                if x.op in TERMINAL:
                    break
                if x.op in DELAYED:
                    if image.contains(pc + 4):
                        slots[pc] = image.fetch(pc + 4)
                    if x.target is None:
                        if x.op == "jalr" or x.rs != 31:
                            indirect.add(pc)
                    else:
                        edge(x.target)
                        if x.op in LINK:
                            calls.add(x.target)
                    if x.op in LINK or (x.op in BRANCH and not (
                            x.op in ("beq", "beql") and x.rs == x.rt)):
                        edge(pc + 8)
                    break
                pc += 4
        self.blocks = []
        words = dict(code)
        for pc, slot in slots.items():
            words[pc + 4] = slot
        # Cap straight runs so there is a bounded interval between event checks.
        for pc in sorted(code):
            if (pc in heads or pc - 4 not in code or len(self.blocks[-1].insns) == 64
                    or code[pc - 4].op in (DELAYED | TERMINAL)):
                self.blocks.append(Block(pc, [], None))
            b = self.blocks[-1]
            b.insns.append(code[pc])
            b.slot = slots.get(pc)
        self.metrics = {
            "roots": [f"0x{x:08x}" for x in self.roots],
            "blocks": len(self.blocks), "words": len(words), "direct_call_targets": len(calls),
            "unresolved_jump_sites": len(indirect),
            "outside_targets": [f"0x{x:08x}" for x in sorted(outside)],
            "unknown": [f"0x{pc:08x}" for pc, x in sorted(words.items()) if x.op == "unknown"],
            "operations": dict(sorted(Counter(x.op for x in words.values()).items())),
        }
