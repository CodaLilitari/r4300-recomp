# Runtime contract

The client allocates the guest memory and CPU. Start with `r43_reset` for a synthetic program or `n64_start` for a console client with a verified, big-endian cartridge. Each execution boundary looks up a statically emitted block by PC. A budget stops at the next block boundary. A block contains up to 64 ordinary instructions plus one delay slot. `R43_LIMIT` is resumable. Other stop reasons describe faults or explicit host stops.

The compiler snapshots jump targets and conditions before executing delay slots. A branch-likely that fails annuls its slot. Loads to the zero register still perform the access. The generated code names registers directly and calls helpers for device access, trapping arithmetic, floating point and long operations. Return addresses can lead to different compiled banks. There is no dynamic opcode dispatch.

## Platform assumptions

- The initial cartridge path models a post-boot NTSC handoff with a one MiB copy. It assumes a client-verified entry, 4 or 8 MiB of RDRAM and a compatible layout. It does not boot firmware.
- The host handles unrecognized execution, invalid memory accesses, misalignment, arithmetic traps and unsupported devices. These stops are diagnostics. A complete VR4300 exception pipeline, full CP0, cache coherency and self-modification are outside the current implementation.
- The Count model advances once per pair of instructions. Interrupt polling happens between blocks. DMA data is copied immediately with approximate completion deadlines. The VI timing is coarse. A client can bind a verified copied interrupt trampoline. The board exposes one digital controller and no storage accessory.
- COP1 uses the host's floating-point implementation. Rounding, exception behavior and some register pair cases still need broader comparison on hardware.
- The native display-list reader supports a subset of Fast3D-family matrices, vertices, paired triangles, fills, scissor, texture rectangles, color-indexed tiles and RGBA5551 targets. Filtering, clipping, blending, the combiner, depth and coverage are approximate or incomplete. A frame is an RDRAM render target, before VI filtering. A failure may leave a partially written target. Present only successfully completed tasks.
- The board leaves task selection and completion policy to the client. Full RSP coverage, arbitrary RDP command streams and simultaneous CPU and RSP execution remain out of scope for this model.

## Cartridge audio

Keep one zero-initialized `n64_rsp` per board. After the guest loads a task into SP memory, a client can call `n64_rsp_run(board, &rsp, budget)` inside its task callback. Each call begins at the board's SP PC, preserves registers and has its own instruction limit. The program can transfer data and instructions through SP DMA. A real BREAK sets HALT and BROKE and honors interrupt-on-break. Check any task-specific completion flags separately. On a limit, unsupported opcode or device failure, inspect `rsp.pc`, `rsp.word` and `rsp.count` and stop the task. A failed run can leave partial writes and cannot resume at a delay slot.

The interpreter covers scalar integer operations and branch delays, SP register access, vector transfers, element selection, 48-bit product accumulation, saturation, selected comparisons and logic. It implements the instructions exercised by an audio program, with independent synthetic checks in [tests/audio.c](../tests/audio.c). It has no built-in command lists or sample tables. It executes synchronously without charging individual RSP cycles to the VR4300.

Set `board->audio` before execution to enable clocked NTSC audio, including for headless measurement. The callback receives a borrowed RDRAM span of interleaved signed 16-bit big-endian left and right samples when a transfer becomes active. Consume or copy it before returning. The AI owns an active transfer and one waiting address and length. A full queue becoming available raises the AI interrupt. Reading AI_LEN reports remaining bytes in eight-byte units. Timing uses the DAC divisor, a 48,681,812 Hz clock and the board's 93,750,000 steps per second. Fractional ticks carry between transfers.

Transfers require enabled DMA and an in-range RDRAM span. A third entry, pausing an active transfer or changing its divider fails visibly. Mid-buffer edits and sample-level bus arbitration are unmodeled. Leaving `board->audio` null retains the old single-timer approximation for comparing earlier traces.

## How to check a new mapping

Start with a short, deterministic memory or register effect. Set the initial bytes to sentinels and check both sides of the expected write. Follow the first bad PC, collect exact memory-transfer ranges and add only verified entry points. Keep title-specific state and all results in the consuming project. A new compiler feature should include a synthetic regression test independent of that project.
