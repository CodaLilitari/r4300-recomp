"""Original, synthetic instructions only. Compile and run the emitted C."""
from pathlib import Path
import json
import os
import shutil
import struct
import subprocess
import sys
from tempfile import TemporaryDirectory
import unittest

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))
from r4300 import translate
from vr4300.decode import decode
from vr4300.graph import Image, Program, candidates

BASE = 0x80001000


def imm(op, s, t, value):
    return op << 26 | s << 21 | t << 16 | (value & 65535)


def special(fn, s=0, t=0, d=0, n=0):
    return s << 21 | t << 16 | d << 11 | n << 6 | fn


def words(*values):
    return struct.pack(">" + "I" * len(values), *values)


STOP = special(13)


def cc():
    for item in (os.getenv("CC"), "clang", r"C:\Program Files\LLVM\bin\clang.exe", "gcc", "cc"):
        if item and shutil.which(item):
            return shutil.which(item)
    raise RuntimeError("Set CC to a C11 compiler")


def compile_run(d, sources, name="test"):
    output = d / (name + (".exe" if os.name == "nt" else ""))
    flags = ["-D_CRT_SECURE_NO_WARNINGS"] if os.name == "nt" else ["-lm"]
    subprocess.run([cc(), "-std=c11", "-Wall", "-Wextra", "-Werror", "-O1", "-I",
                    ROOT / "runtime", *sources, *sorted((ROOT / "runtime").glob("*.c")),
                    *flags, "-o", output], cwd=d, timeout=90, check=True)
    subprocess.run([output], cwd=d, check=True, timeout=10)


class Analysis(unittest.TestCase):
    def test_fields(self):
        x = decode(BASE, imm(5, 8, 9, -3))
        self.assertEqual((x.op, x.rs, x.rt, x.target), ("bne", 8, 9, BASE - 8))
        self.assertEqual(decode(0x8ffffffc, 3 << 26).target, 0x90000000)
        self.assertEqual(decode(BASE, imm(0x3f, 2, 4, -1)).op, "sd")
        self.assertEqual(decode(BASE, 0x12 << 26).op, "unknown")

    def test_truncated(self):
        for data in (b"", b"abc", b"\0" * 5):
            with self.assertRaises(ValueError):
                Image(data, BASE)
        img = Image(words(0, STOP), BASE)
        for roots in ([], [BASE + 2], [BASE + 12]):
            with self.assertRaises(ValueError):
                Program(img, roots)

    def test_pointer_and_constants(self):
        img = Image(words(imm(15, 0, 1, 0x8000), imm(9, 1, 1, 0x1008),
                          STOP, BASE), BASE)
        hints = candidates(img, BASE + 12, BASE + 12)
        self.assertEqual(hints["address"], {BASE + 8})
        self.assertEqual(hints["pointer"], {BASE})

    def test_delay_as_normal_destination(self):
        # An ordinary edge enters the same instruction that another branch uses as a slot.
        img = Image(words(imm(4, 5, 6, 0), imm(9, 2, 2, 1), STOP), BASE)
        p = Program(img, [BASE])
        self.assertEqual([b.start for b in p.blocks], [BASE, BASE+4, BASE+8])
        self.assertEqual(p.metrics["words"], 3)

    def test_stops_and_mapping(self):
        with TemporaryDirectory() as t:
            d = Path(t)
            with self.assertRaises(ValueError):
                translate(words(STOP), {"base": BASE, "roots": [BASE], "sha256": "wrong"}, d)
            with self.assertRaises(ValueError):
                translate(words(STOP), {"base": BASE, "roots": [BASE], "name": "a-b"}, d)
            with self.assertRaises(ValueError):
                translate(words(STOP, 0), {"base": BASE, "roots": [BASE],
                         "tables": [{"address": BASE+4, "count": 1}]}, d)
            spec = {"base": BASE, "roots": [BASE], "offset": 4}
            report = translate(words(0, 0x12 << 26), spec, d)
            self.assertEqual(report["unknown"], [hex(BASE)])
            self.assertEqual(json.loads((d / "recomp.json").read_bytes()), report)


class Execution(unittest.TestCase):
    def test_cpu(self):
        # Independent fragments share one generated code map and one C compilation.
        fragments = [
            [imm(9, 0, 1, -2), imm(9, 1, 0, 5), special(56, t=1, d=2, n=3), STOP],
            [imm(9, 0, 1, 1), imm(4, 1, 0, 2), imm(9, 0, 1, 0), imm(9, 0, 2, 7), STOP],
            [imm(9, 0, 1, 1), imm(20, 1, 0, 2), imm(9, 0, 3, 8), STOP, STOP],
            [special(9, s=4, d=4), special(37, s=4, d=2), STOP],
            [imm(43, 4, 1, 0), imm(32, 4, 2, 0), imm(39, 4, 3, 0), STOP],
            [imm(34, 4, 1, 1), imm(38, 4, 1, 4), imm(42, 4, 1, 9), imm(46, 4, 1, 12), STOP],
            [imm(35, 4, 1, 1), STOP],
            [imm(8, 1, 1, 1), STOP],
            [imm(48, 4, 1, 0), imm(9, 1, 1, 8), imm(56, 4, 1, 0), imm(56, 4, 2, 0), STOP],
            [0x12 << 26],
            [imm(5, 1, 0, -1), imm(9, 1, 1, -1), STOP],
            [imm(63, 4, 1, 0), imm(55, 4, 2, 0), STOP],
            [imm(17, 4, 1, 2 << 11), imm(17, 16, 2, (2 << 11) | (4 << 6)),
             imm(17, 0, 2, 4 << 11), STOP],
            [imm(35, 4, 0, 1), STOP],
            [special(8, s=4), special(8, s=5)],
            [(0xabcde << 6) | STOP],
            [special(8, s=4)],
        ]
        roots, data = [], bytearray()
        for fragment in fragments:
            roots.append(BASE + len(data))
            data.extend(words(*fragment))
        with TemporaryDirectory() as tmp:
            d = Path(tmp)
            rep = translate(data, {"base": BASE, "roots": roots}, d, 4)
            (d / "entries.h").write_text("static const uint32_t roots[] = {" +
                                          ",".join(map(hex, roots)) + "};\n")
            harness = d / "cpu.c"
            shutil.copyfile(ROOT / "tests/cpu.c", harness)
            compile_run(d, [harness, *(d / p for p in rep["sources"])])

    def test_board(self):
        with TemporaryDirectory() as tmp:
            compile_run(Path(tmp), [ROOT / "tests/platform.c"])

    def test_audio(self):
        with TemporaryDirectory() as tmp:
            compile_run(Path(tmp), [ROOT / "tests/audio.c"])


if __name__ == "__main__":
    unittest.main()
