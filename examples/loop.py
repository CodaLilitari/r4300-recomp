"""Make an original, tiny input. The generated example lives outside the checkout."""
import argparse
from pathlib import Path
import json
import struct

p = argparse.ArgumentParser()
p.add_argument("output", type=Path)
out = p.parse_args().output.resolve()
if any((d / ".git").exists() for d in (out, *out.parents)):
    p.error("Use an output directory outside version control")
out.mkdir(exist_ok=True, parents=True)
words = [
    0x24010003,  # counter = 3
    0x2421ffff,  # --counter
    0x1420fffe,  # repeat while nonzero
    0x24420001,  # delay slot, ++result on both paths
    0x0000000d,  # stop
]
(out / "loop.bin").write_bytes(struct.pack(">5I", *words))
(out / "map.json").write_text(json.dumps({"base": "0x80001000", "roots": ["0x80001000"]}) + "\n")
