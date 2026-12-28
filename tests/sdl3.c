/* Synthetic RGB ramp, stereo buffers and event injection on SDL dummy drivers. */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <SDL3/SDL.h>
#include "r43_sdl.h"

static void key(Uint32 type, SDL_Scancode scancode) {
    SDL_Event event = {0};
    event.type = type;
    event.key.scancode = scancode;
    assert(SDL_PushEvent(&event));
}

int main(void) {
    static uint8_t pixels[2 * 256 * 128];
    n64 board = {0};
    n64_display target = {0};
    board.cpu.ram = pixels;
    board.cpu.ram_size = sizeof pixels;
    target.width = 256;
    target.height = 128;
    r43_sdl *v = r43_sdl_open("Synthetic SDL3 check", 256, 128, true);
    if (!v) {
        fprintf(stderr, "SDL init: %s\n", r43_sdl_error());
        return 1;
    }
    assert(!strcmp(SDL_GetCurrentVideoDriver(), "dummy"));
    assert(!r43_sdl_present(v, &board, &target, true));
    for (unsigned pass = 0; pass < 2; ++pass) {
        for (unsigned i = 0; i < 32768; ++i) {
            unsigned word = (i * 2) | pass;
            pixels[2*i] = (uint8_t)(word >> 8);
            pixels[2*i+1] = (uint8_t)word;
        }
        ++target.frames;
        if (!r43_sdl_present(v, &board, &target, true)) {
            fprintf(stderr, "SDL readback: %s\n", r43_sdl_error());
            return 2;
        }
    }
    target.address = 2;
    assert(!r43_sdl_present(v, &board, &target, false));
    target.address = 0;
    target.width = 128;
    target.height = 64;
    assert(r43_sdl_present(v, &board, &target, false));
    assert(!r43_sdl_present(v, &board, &target, true)); /* not 1:1 */
    assert(r43_sdl_poll(v));
    assert(!r43_sdl_buttons(v));
    static const uint8_t stereo[2048] = {0x40, 0, 0xc0, 0};
    assert(!r43_sdl_audio_queued(v));
    assert(!r43_sdl_audio(v, NULL, 8, 24000));
    assert(!r43_sdl_audio(v, stereo, 3, 24000));
    assert(!r43_sdl_audio(v, stereo, 8, 0));
    assert(r43_sdl_audio(v, stereo, 256, 24000));
    assert(!strcmp(SDL_GetCurrentAudioDriver(), "dummy"));
    assert(r43_sdl_audio_queued(v) == 256); /* paused until primed */
    for (unsigned i = 0; i < 3; ++i) assert(r43_sdl_audio(v, stereo, sizeof stereo, 24000));
    Uint64 until = SDL_GetTicks() + 1500;
    while (r43_sdl_audio_queued(v) >= 6400 && SDL_GetTicks() < until) SDL_Delay(5);
    assert(r43_sdl_audio_queued(v) >= 0 && r43_sdl_audio_queued(v) < 6400);
    for (unsigned i = 0; i < 200; ++i) {
        assert(r43_sdl_audio(v, stereo, sizeof stereo, 24000));
        assert(r43_sdl_audio_queued(v) <= 14400 + (int)sizeof stereo);
    }
    key(SDL_EVENT_KEY_DOWN, SDL_SCANCODE_Z);
    key(SDL_EVENT_KEY_DOWN, SDL_SCANCODE_RETURN);
    key(SDL_EVENT_KEY_DOWN, SDL_SCANCODE_RIGHT);
    key(SDL_EVENT_KEY_DOWN, SDL_SCANCODE_TAB);
    assert(r43_sdl_poll(v));
    assert(r43_sdl_buttons(v) == 0x91000000u && r43_sdl_fast_forward(v));
    assert(r43_sdl_audio(v, stereo, sizeof stereo, 24000));
    assert(r43_sdl_audio_queued(v) == 0);
    key(SDL_EVENT_KEY_UP, SDL_SCANCODE_Z);
    assert(r43_sdl_poll(v));
    assert(r43_sdl_buttons(v) == 0x11000000u);
    SDL_Event lost = {0};
    lost.type = SDL_EVENT_WINDOW_FOCUS_LOST;
    assert(SDL_PushEvent(&lost));
    assert(r43_sdl_poll(v));
    assert(!r43_sdl_buttons(v) && !r43_sdl_fast_forward(v));
    assert(r43_sdl_audio(v, stereo, 128, 24000));
    assert(r43_sdl_audio_queued(v) == 128);
    assert(r43_sdl_audio(v, stereo, 256, 32000));
    assert(r43_sdl_audio_queued(v) == 256);
    r43_sdl_pace(v, 2, 60);
    r43_sdl_pace(v, 5, 0);
    key(SDL_EVENT_KEY_DOWN, SDL_SCANCODE_ESCAPE);
    assert(!r43_sdl_poll(v));
    r43_sdl_close(v);
    return 0;
}
