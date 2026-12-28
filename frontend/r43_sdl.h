/* Optional SDL3 host for display, stereo audio and a digital controller.
 * Use on the main thread. One window owns the event queue. */
#ifndef R43_SDL_H
#define R43_SDL_H
#include <stdbool.h>
#include "display.h"

typedef struct r43_sdl r43_sdl;

/* A hidden window starts no gamepad subsystem. Useful for replay tests. */
r43_sdl *r43_sdl_open(const char *title, int width, int height, bool hidden);
void r43_sdl_close(r43_sdl *);
const char *r43_sdl_error(void);

/* Poll before each frame. False means the user closed the window. */
bool r43_sdl_poll(r43_sdl *);
uint32_t r43_sdl_buttons(const r43_sdl *); /* word suitable for n64.joypad */
bool r43_sdl_fast_forward(const r43_sdl *);

/* Submit one big-endian signed 16-bit stereo DMA buffer. Opens the playback
 * device lazily. Fast-forward discards audio and clears the playback queue. */
bool r43_sdl_audio(r43_sdl *, const uint8_t *pcm, uint32_t bytes, uint32_t hz);
int r43_sdl_audio_queued(const r43_sdl *); /* input bytes, -1 on error */

/* Call after n64_draw succeeds. Verification requires a 1:1 output window. */
bool r43_sdl_present(r43_sdl *, const n64 *, const n64_display *, bool verify);

/* Optional pacing from the client's VI count. Pass the field rate in Hz. */
void r43_sdl_pace(r43_sdl *, uint32_t fields, uint32_t hz);

#endif
