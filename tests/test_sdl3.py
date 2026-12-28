"""SDL3 is an optional host dependency. Enable with SDL3_DIR or R43_TEST_SDL3."""
import os
from pathlib import Path
import shlex
import shutil
import subprocess
import tempfile
import unittest

from test_translation import ROOT, cc


class Presentation(unittest.TestCase):
    @unittest.skipUnless(os.environ.get("SDL3_DIR") or os.environ.get("R43_TEST_SDL3"),
                         "set SDL3_DIR (Windows SDK) or R43_TEST_SDL3=1 (pkg-config)")
    def test_sdl3(self):
        with tempfile.TemporaryDirectory() as tmp:
            d = Path(tmp)
            if os.name == "nt":
                sdk = Path(os.environ["SDL3_DIR"]).resolve()
                lib = sdk / "lib/x64"
                flags = ["-I", sdk / "include", lib / "SDL3.lib"]
                shutil.copyfile(lib / "SDL3.dll", d / "SDL3.dll")
            else:
                flags = shlex.split(subprocess.check_output(
                    ["pkg-config", "--cflags", "--libs", "sdl3"], text=True, timeout=10))
            exe = d / ("sdltest.exe" if os.name == "nt" else "sdltest")
            subprocess.run([cc(), "-std=c11", "-Wall", "-Wextra", "-Werror", "-O2",
                            "-I", ROOT / "runtime", "-I", ROOT / "frontend",
                            ROOT / "tests/sdl3.c", ROOT / "frontend/r43_sdl.c", *flags,
                            "-o", exe], cwd=d, check=True, timeout=90)
            env = dict(os.environ, SDL_VIDEODRIVER="dummy", SDL_RENDER_DRIVER="software",
                       SDL_AUDIODRIVER="dummy")
            subprocess.run([exe], env=env, cwd=d, check=True, timeout=20)
