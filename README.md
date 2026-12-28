# r4300-recomp

An independent static recompiler for Nintendo 64 VR4300 code. Python follows a big-endian MIPS III image and emits portable C11 basic blocks. The runtime handles address translation, cartridge transfers, controller packets, a subset of Fast3D-family graphics and [signal-processor audio tasks](docs/runtime.md#cartridge-audio). An optional [SDL3 frontend](docs/sdl3.md) presents frames, streams stereo audio, handles digital input and paces playback.

**Early development.** A client project has run a US cartridge through startup, its title menu and combat in a dynamically loaded first level. The client supplies the mappings and the host policy. Unknown VR4300 targets stop with the guest PC. The CPU runs only statically compiled blocks. A separate bounded interpreter executes a subset of RSP instructions. This project does not recover the original source, names or types.

## Run the tests

Use Python 3.10 or newer and a C11 compiler. The core tests compile original synthetic programs in a temporary directory. No ROM, console SDK, firmware, external package or network access is needed.

```sh
python -B -m unittest discover -s tests -v
```

Set `CC` to the path of Clang or GCC if compiler discovery selects the wrong tool. The initial development host uses 64-bit Clang on Windows. To include the SDL3 test, set `SDL3_DIR` to the Windows x64 VC SDK root, or `R43_TEST_SDL3=1` on a system with pkg-config and SDL3. The test uses a hidden window and the dummy video and audio drivers.

## Try an example

Create a tiny input and mapping outside the checkout, then generate C. The example holds a three-iteration loop, a delay slot and a deliberate break. No console code is needed.

```sh
python -B examples/loop.py ../r43-example
python -B r4300.py ../r43-example/loop.bin --map ../r43-example/map.json --out ../r43-example/gen
```

On a Clang or GCC installation with a POSIX shell, compile it as follows.

```sh
cc -std=c11 -O2 -Iruntime ../r43-example/gen/*.c runtime/r43.c examples/host.c -o ../r43-example/loop
../r43-example/loop
```

In PowerShell with Clang and the Windows C toolchain installed, use these commands.

```powershell
$units = (Get-ChildItem -LiteralPath ../r43-example/gen -Filter *.c).FullName
clang -std=c11 -O2 -Iruntime $units runtime/r43.c examples/host.c -o ../r43-example/loop.exe
& ../r43-example/loop.exe
```

The loop leaves 3 in register 2 and stops at `80001010`. The host checks both before reporting success.

## Use a mapped image

The required JSON fields are `base` and `roots`, a virtual address and a list of entry addresses. Numeric fields accept integers or base-prefixed strings. Optional fields include the byte `offset` into the input, the mapped byte `size`, the full input `sha256`, and a unique C symbol prefix `name` for an overlay. The default prefix is `r43`.

- `tables` is a list of objects containing `address` and `count`. Each describes an array of big-endian entry pointers within the image.
- `scan` accepts a contiguous code boundary `text_end` and a pointer search start `data_at`. The gap can hold non-CPU code. Optional `after_jump` adds candidates after unconditional jumps and return slots. This pass is heuristic. Review the results before using it for a new title.
- The generator emits a sorted dispatcher, block translation units and `recomp.json`. Compile exactly the files in the report's `sources` list. Reusing an output folder may leave obsolete units on disk.
- `words` counts distinct translated addresses in this mapping, including delay slots. Entry candidates can fall inside functions. These counts do not measure progress toward a source port.
- A consumer can set `cpu.overlay`, `overlay_base` and `overlay_end` for a banked range. Switch the map only after validating the entire data transfer. The cache checks the map's identity on a hit.

See [the runtime contract](docs/runtime.md) and [sources of hardware information](docs/references.md).

## Repository boundary

Keep cartridge images, extracted code, generated translations, game-specific configuration, SDKs and screenshots outside this repository. This project has its own decoder, analysis, emitter and C runtime. It shares no implementation with N64Recomp or a console emulator.

Copyright 2026 Andrei Kiralv. See [LICENSE](LICENSE), [the attribution addendum](LICENSE-ADDENDUM.md) and [NOTICE](NOTICE).
