# SDL3 frontend

The optional host in `frontend/r43_sdl.c` provides a window, keyboard, one gamepad and stereo playback. It presents a completed RGBA5551 framebuffer from the software renderer. The CPU, renderer and [RSP audio runner](runtime.md#cartridge-audio) can also run headless.

Compile the frontend as a separate C11 translation unit with the `runtime`, `frontend` and SDL3 include directories. Link the result with the client, its compiled program, the runtime and SDL3. On Windows the x64 VC development package includes `lib/x64/SDL3.lib` and `lib/x64/SDL3.dll`. Put the DLL next to the executable. The development tests used SDL 3.4.2. No SDL binaries ship here.

## Client loop

Use the main thread. The window owns the SDL event queue. The client owns the CPU, memory, task policy and exit handling. Open once, use the same handle across frames and close it at shutdown.

```c
#include "r43_sdl.h"

static bool show_frame(r43_sdl *video, n64 *board, const n64_display *frame) {
    /* The caller has already completed n64_draw for this frame. */
    if (!r43_sdl_poll(video)) return false;
    board->joypad = r43_sdl_buttons(video);
    if (!r43_sdl_present(video, board, frame, false)) return false;
    r43_sdl_pace(video, board->fields, 60);
    return true;
}
```

Create a window with `r43_sdl_open("Preview", 960, 720, false)`. A null handle indicates failure. Read errors with `r43_sdl_error()`. A false return from `r43_sdl_poll` means the user requested closure. Call `r43_sdl_close(video)` when done. Use a client-selected field rate or omit pacing for bounded runs.

The host preserves aspect ratio, uses nearest-neighbor sampling, and ignores the framebuffer's low coverage bit for presentation. Keyboard and gamepad buttons are combined. The controller word uses the high half for digital buttons with a centered analog stick.

| N64 | Keyboard | Gamepad |
| --- | --- | --- |
| D-pad | Arrow keys | D-pad or left stick |
| A, B | Z, X | South, west |
| Start | Enter | Start |
| Z | Left Shift | Left trigger |
| L, R | Q, E | Left and right shoulder |
| C up, left, down, right | I, J, K, L | Right stick, with north and east also mapped to up and right |

F11 toggles fullscreen and Esc closes the window. Holding Tab disables the optional pacing delay and discards incoming audio. Release Tab to resume from current guest time.

## Playback

Call `r43_sdl_audio(video, pcm, bytes, hz)` from the board's audio callback. The frontend opens the default playback device on first use. Pass the unmodified signed 16-bit big-endian stereo bytes. SDL converts to the device format. A false return lets the client report `r43_sdl_error()` and decide whether to stop or continue without output.

For live playback call `r43_sdl_pace` at transfer and presentation boundaries using the same VI count. The queue starts after about 60 ms of input. Small adjustments to the host deadline compensate for clock drift. Unpaced runs discard backlog when queued input exceeds 150 ms. `r43_sdl_audio_queued` reports input bytes. The queue depth never affects guest AI status or CPU timing.

## Verification

For a reproducible test, open a hidden window with the same dimensions as the framebuffer. Disable pacing and supply scripted input in the client. Set the final argument of `r43_sdl_present` to true to read back the final frame and compare every five-bit color channel to the guest memory. This check needs 1:1 pixel output. A scaled or mismatched result fails.

The SDL3 test sends a synthetic color ramp covering all RGB555 colors with both values of the extra bit. It also checks input, focus loss, exit, texture resizing, invalid buffers, stream consumption, the queue bound, rate changes and mute and resume. These tests use the dummy drivers and require no ROM, display or sound card.

```powershell
$env:SDL3_DIR = 'D:\deps\SDL3-3.4.2'
python -B -m unittest discover -s tests -v
```

```sh
R43_TEST_SDL3=1 python3 -B -m unittest discover -s tests -v
```
