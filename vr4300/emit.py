"""Lower statically identified blocks to plain C11. Edges end at a host dispatch boundary."""
from __future__ import annotations

from .decode import DELAYED, LINK, LIKELY, TERMINAL


def u32(n):
    return f"0x{n & 0xffffffff:08x}u"


def const(n):
    return f"UINT64_C({n & 0xffffffffffffffff})"


def reg(i):
    return f"c->g[{i}]" if i else "UINT64_C(0)"


def setreg(i, expr):
    return f"c->g[{i}] = {expr};" if i else f"(void)({expr});"


def word(expr):
    return f"r43_word((uint32_t)({expr}))"


def relation(op, a, b):
    if op.endswith("u"):
        less = f"{a} < {b}"
    else:
        less = f"r43_lt({a}, {b})"
    if op.startswith("tge"):
        return f"!({less})"
    if op.startswith("teq"):
        return f"{a} == {b}"
    if op.startswith("tne"):
        return f"{a} != {b}"
    return less


def arithmetic(x):
    op = x.op
    a, b = reg(x.rs), reg(x.rt)
    if op == "lui":
        return setreg(x.rt, word(u32(x.imm << 16)))
    if op in ("mfhi", "mflo"):
        return setreg(x.rd, "c->" + op[2:])
    if op in ("mthi", "mtlo"):
        return f"c->{op[2:]} = {a};"
    if op.startswith(("mult", "dmult", "div", "ddiv")):
        return "r43_{}(c, {}, {}, {}, {});".format(
            "mult" if "mult" in op else "div", a, b, 64 if op.startswith("d") else 32,
            int(not op.endswith("u")))
    if op.startswith(("sll", "srl", "sra", "dsll", "dsrl", "dsra")):
        wide = op.startswith("d")
        count = (f"({a} & {63 if wide else 31})" if op.endswith("v")
                 else str(x.sa + (32 if op.endswith("32") else 0)))
        if "sra" in op:
            expr = f"r43_sra({b if wide else word(b)}, {count})"
        elif "sll" in op:
            expr = f"{b} << {count}"
        else:
            expr = f"{b if wide else '(uint32_t)' + b} >> {count}"
        return setreg(x.rd, expr if wide else word(expr))
    if op in ("and", "or", "xor", "nor", "andi", "ori", "xori"):
        base = op.rstrip("i")
        rhs = const(x.uimm) if op.endswith("i") else b
        sym = {"and": "&", "or": "|", "xor": "^", "nor": "|"}[base]
        expr = f"({a} {sym} {rhs})"
        return setreg(x.rt if op.endswith("i") else x.rd, ("~" if op == "nor" else "") + expr)
    if op.startswith(("slt", "tlt", "tge", "teq", "tne")):
        expr = relation(op, a, const(x.imm) if "i" in op else b)
        if op.startswith("t"):
            return f"if ({expr}) r43_fail(c, R43_TRAP, c->pc);"
        return setreg(x.rt if "i" in op else x.rd, expr)
    if op.startswith(("add", "sub", "dadd", "dsub")):
        dest, rhs = (x.rt, const(x.imm)) if "i" in op else (x.rd, b)
        sub, wide = "sub" in op, op.startswith("d")
        if not op.endswith("u"):
            expr = f"r43_checked(c, {a}, {rhs}, {64 if wide else 32}, {int(sub)})"
            return guarded(dest, expr)
        expr = f"{a} {'-' if sub else '+'} {rhs}"
        return setreg(dest, expr if wide else word(expr))
    return None


def guarded(dest, expr):
    return "{ uint64_t v = " + expr + "; if (c->stop) return; " + setreg(dest, "v") + " }"


def memory(x):
    op = x.op
    addr = f"(uint32_t)({reg(x.rs)} + {const(x.imm)})"
    if op in ("lb", "lbu", "lh", "lhu", "lw", "lwu", "ld", "ll", "lld"):
        width = 4 if op == "ll" else 8 if op == "lld" else {"b": 1, "h": 2, "w": 4, "d": 8}[op[1]]
        fn = "linked" if op in ("ll", "lld") else "load"
        expr = f"r43_{fn}(c, {addr}, {width})"
        if not op.endswith("u") and width < 8:
            expr = f"r43_sign({expr}, {width * 8})"
        return guarded(x.rt, expr)
    if op in ("sb", "sh", "sw", "sd"):
        width = {"b": 1, "h": 2, "w": 4, "d": 8}[op[1]]
        return f"r43_store(c, {addr}, {width}, {reg(x.rt)});"
    if op in ("sc", "scd"):
        return guarded(x.rt, f"r43_conditional(c, {addr}, {4 if op == 'sc' else 8}, {reg(x.rt)})")
    if op in ("lwl", "lwr", "ldl", "ldr", "swl", "swr", "sdl", "sdr"):
        width = 4 if op[1] == "w" else 8
        args = f"c, {addr}, {width}, {int(op.endswith('l'))}, {reg(x.rt)}"
        if op.startswith("s"):
            return f"r43_partial({args});"
        expr = f"r43_merge({args})"
        return guarded(x.rt, word(expr) if width == 4 else expr)
    if op in ("lwc1", "ldc1", "swc1", "sdc1"):
        n = 4 if op[1] == "w" else 8
        if op[0] == "l":
            return (f"{{ uint64_t v = r43_load(c, {addr}, {n}); if (c->stop) return; "
                    f"r43_set{8*n}(c, {x.rt}, (uint{8*n}_t)v); }}")
        return f"r43_store(c, {addr}, {n}, r43_f{8*n}(c, {x.rt}));"
    return None


def fp(x):
    op, fmt, fs, ft, fd = x.op, x.rs, x.rd, x.rt, x.sa
    if op == "mfc1":
        return setreg(ft, word(f"r43_f32(c, {fs})"))
    if op == "dmfc1":
        return guarded(ft, f"r43_f64(c, {fs})")
    if op in ("mtc1", "dmtc1"):
        n = 32 if op == "mtc1" else 64
        return f"r43_set{n}(c, {fs}, (uint{n}_t){reg(ft)});"
    if op == "cfc1" and fs in (0, 31):
        return setreg(ft, word("c->fcsr" if fs else "0xa00u"))
    if op == "ctc1" and fs == 31:
        return f"c->fcsr = (uint32_t){reg(ft)};"
    if not op.startswith("f"):
        return None
    a, b = f"r43_real(c, {fs}, {fmt})", f"r43_real(c, {ft}, {fmt})"
    if op.startswith("fcmp"):
        return f"r43_fcmp(c, {a}, {b}, {int(op[4:])});"
    if op.endswith(("_w", "_l")):
        mode = {"ftrunc": "1", "fceil": "2", "ffloor": "3",
                "fround": "0", "fcvt": "c->fcsr"}[op[:-2]]
        return f"r43_convert(c, {fd}, {32 if op[-1] == 'w' else 64}, {a}, {mode});"
    if op in ("fmov", "fneg", "fabs"):
        bits = 32 if fmt == 16 else 64
        sign = f"(UINT{bits}_C(1) << {bits-1})"
        mod = {"fmov": "", "fneg": f" ^ {sign}", "fabs": f" & ~{sign}"}[op]
        return f"r43_set{bits}(c, {fd}, r43_f{bits}(c, {fs}){mod});"
    if op in ("fcvt_s", "fcvt_d"):
        return f"r43_put_real(c, {fd}, {16 if op == 'fcvt_s' else 17}, {a});"
    if op == "fsqrt":
        expr = f"sqrt({a})"
    else:
        sym = {"fadd": "+", "fsub": "-", "fmul": "*", "fdiv": "/"}[op]
        expr = f"{a} {sym} {b}"
    return f"r43_put_real(c, {fd}, {fmt}, {expr});"


def simple(x):
    op = x.op
    if op == "sync":
        return "(void)c;"
    if op == "cache":
        return "++c->cache_ops;"
    if op == "mfc0":
        return setreg(x.rt, word(f"c->cp0[{x.rd}]"))
    if op == "mtc0":
        return f"r43_cop_write(c, {x.rd}, (uint32_t){reg(x.rt)});"
    if op.startswith("tlb"):
        return "r43_tlb_op(c, R43_" + op.upper() + ");"
    if op == "eret":
        return "r43_eret(c);"
    if op == "break":
        code = (x.rs << 15) | (x.rt << 10) | (x.rd << 5) | x.sa
        return f"r43_fail(c, R43_BREAK, {code});"
    if op == "syscall":
        return "r43_fail(c, R43_SYSCALL, c->pc);"
    if op in DELAYED:
        return "r43_fail(c, R43_BAD_DELAY, c->pc);"
    code = arithmetic(x) or memory(x) or fp(x)
    if code is not None:
        return code
    return "r43_fail(c, R43_OPCODE, c->pc);"


def branch(x):
    op, a, b = x.op, reg(x.rs), reg(x.rt)
    if op.startswith("beq"):
        return "1" if a == b else f"{a} == {b}"
    if op.startswith("bne"):
        return "0" if a == b else f"{a} != {b}"
    if op.startswith("blez"):
        return f"!r43_lt(0, {a})"
    if op.startswith("bgtz"):
        return f"r43_lt(0, {a})"
    if op.startswith("bltz"):
        return f"r43_lt({a}, 0)"
    if op.startswith("bgez"):
        return f"!r43_lt({a}, 0)"
    if op.startswith("bc1"):
        return f"((c->fcsr >> 23) & 1u) == {int(op[3] == 't')}"
    return "1"


def block(b, name="r43"):
    yield f"void {name}_b_{b.start:08x}(r43 *c) {{"
    for x in b.insns:
        yield f"    r43_tick(c, {u32(x.pc)});"
        if x.op in DELAYED:
            # Read the condition and destination before writing a link or executing the slot.
            dest = u32(x.target) if x.target is not None else f"(uint32_t){reg(x.rs)}"
            nxt = u32(x.pc + 8)
            yield f"    const int take = {branch(x)};"
            yield f"    const uint32_t target = take ? {dest} : {nxt};"
            if x.op in LINK:
                yield "    " + setreg(x.rd if x.op == "jalr" else 31, word(nxt))
            if x.op in LIKELY:
                yield "    if (take) {"
            else:
                yield "    {"
            if b.slot is None:
                yield f"        r43_fail(c, R43_BAD_DELAY, {u32(x.pc + 4)});"
            else:
                yield f"        r43_tick(c, {u32(b.slot.pc)});"
                yield "        " + simple(b.slot)
            yield "    }"
            yield "    if (!c->stop) c->pc = target;"
            break
        yield "    " + simple(x)
        if x.op in TERMINAL:
            break
        yield "    if (c->stop) return;"
    else:
        yield "    c->pc = " + u32(b.insns[-1].pc + 4) + ";"
    yield "}"


def emit(program, directory, chunk=96, name="r43"):
    if chunk < 1:
        raise ValueError("Chunk size must be positive")
    if not name.isascii() or not name.isidentifier() or name.startswith("_"):
        raise ValueError("Invalid C symbol prefix")
    directory.mkdir(parents=True, exist_ok=True)
    blocks = program.blocks
    head = '/* Locally generated by r4300-recomp. */\n#include "r43.h"\n#include <math.h>\n'
    names = []
    for i in range(0, len(blocks), chunk):
        path = directory / f"blocks_{i // chunk:04d}.c"
        contents = head + "".join("\n".join(block(b, name)) + "\n" for b in blocks[i:i+chunk])
        if not path.exists() or path.read_text(encoding="utf-8") != contents:
            path.write_text(contents, encoding="utf-8", newline="\n")
        names.append(path)
    lines = [head]
    lines.extend(f"extern void {name}_b_{b.start:08x}(r43 *);" for b in blocks)
    lines.append("static const r43_block map[] = {")
    lines.extend(f"    {{ {u32(b.start)}, {name}_b_{b.start:08x} }}," for b in blocks)
    lines += ["};", "const r43_program " + name + "_compiled = {map, sizeof map / sizeof *map};"]
    path = directory / "dispatch.c"
    path.write_text("\n".join(lines) + "\n", encoding="utf-8", newline="\n")
    return names + [path]
