/* Optional SDL3 frontend. Only this translation unit depends on SDL. */
#include "r43_sdl.h"
#include <SDL3/SDL.h>

struct r43_sdl {
    SDL_Window *win;
    SDL_Renderer *renderer;
    SDL_Texture *screen;
    SDL_Gamepad *pad;
    SDL_AudioStream *stream;
    Uint32 rate;
    bool playing;
    SDL_InitFlags flags;
    int tex_w, tex_h;
    bool quit, keys[SDL_SCANCODE_COUNT];
    Uint64 due;
    Uint32 last_field;
};

const char *r43_sdl_error(void) {
    return SDL_GetError();
}

void r43_sdl_close(r43_sdl *v) {
    if (!v) return;
    if (v->stream) SDL_DestroyAudioStream(v->stream);
    if (v->pad) SDL_CloseGamepad(v->pad);
    if (v->screen) SDL_DestroyTexture(v->screen);
    if (v->renderer) SDL_DestroyRenderer(v->renderer);
    if (v->win) SDL_DestroyWindow(v->win);
    SDL_QuitSubSystem(v->flags);
    SDL_free(v);
}

r43_sdl *r43_sdl_open(const char *title, int width, int height, bool hidden) {
    r43_sdl *v = SDL_calloc(1, sizeof *v);
    if (!v) return NULL;
    v->flags = SDL_INIT_VIDEO | (hidden ? 0 : SDL_INIT_GAMEPAD);
    if (!SDL_InitSubSystem(v->flags)) {
        SDL_free(v);
        return NULL;
    }
    if (!SDL_CreateWindowAndRenderer(title, width, height,
            hidden ? SDL_WINDOW_HIDDEN : SDL_WINDOW_RESIZABLE, &v->win, &v->renderer)) {
        r43_sdl_close(v);
        return NULL;
    }
    return v;
}

static Uint32 keyboard(const bool *k) {
    return (k[SDL_SCANCODE_Z] << 15) | (k[SDL_SCANCODE_X] << 14) |
           (k[SDL_SCANCODE_LSHIFT] << 13) | (k[SDL_SCANCODE_RETURN] << 12) |
           (k[SDL_SCANCODE_UP] << 11) | (k[SDL_SCANCODE_DOWN] << 10) |
           (k[SDL_SCANCODE_LEFT] << 9) | (k[SDL_SCANCODE_RIGHT] << 8) |
           (k[SDL_SCANCODE_Q] << 5) | (k[SDL_SCANCODE_E] << 4) |
           (k[SDL_SCANCODE_I] << 3) | (k[SDL_SCANCODE_K] << 2) |
           (k[SDL_SCANCODE_J] << 1) | k[SDL_SCANCODE_L];
}

static Uint32 gamepad(SDL_Gamepad *pad) {
    if (!pad) return 0;
    const SDL_GamepadButton buttons[] = {
        SDL_GAMEPAD_BUTTON_EAST, SDL_GAMEPAD_BUTTON_INVALID,
        SDL_GAMEPAD_BUTTON_INVALID, SDL_GAMEPAD_BUTTON_NORTH,
        SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, SDL_GAMEPAD_BUTTON_LEFT_SHOULDER,
        SDL_GAMEPAD_BUTTON_INVALID, SDL_GAMEPAD_BUTTON_INVALID,
        SDL_GAMEPAD_BUTTON_DPAD_RIGHT, SDL_GAMEPAD_BUTTON_DPAD_LEFT,
        SDL_GAMEPAD_BUTTON_DPAD_DOWN, SDL_GAMEPAD_BUTTON_DPAD_UP,
        SDL_GAMEPAD_BUTTON_START, SDL_GAMEPAD_BUTTON_INVALID,
        SDL_GAMEPAD_BUTTON_WEST, SDL_GAMEPAD_BUTTON_SOUTH
    };
    Uint32 mask = 0;
    for (unsigned i = 0; i < 16; ++i)
        if (buttons[i] != SDL_GAMEPAD_BUTTON_INVALID && SDL_GetGamepadButton(pad, buttons[i]))
            mask |= 1u << i;
    int x = SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFTX);
    int y = SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFTY);
    mask |= x < -16000 ? 0x200 : x > 16000 ? 0x100 : 0;
    mask |= y < -16000 ? 0x800 : y > 16000 ? 0x400 : 0;
    x = SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_RIGHTX);
    y = SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_RIGHTY);
    mask |= x < -16000 ? 2 : x > 16000 ? 1 : 0;
    mask |= y < -16000 ? 8 : y > 16000 ? 4 : 0;
    if (SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFT_TRIGGER) > 15000) mask |= 0x2000;
    return mask;
}

bool r43_sdl_poll(r43_sdl *v) {
    SDL_Event e;
    while (SDL_PollEvent(&e)) {
        if (e.type == SDL_EVENT_QUIT || e.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED)
            v->quit = true;
        if (e.type == SDL_EVENT_KEY_DOWN || e.type == SDL_EVENT_KEY_UP) {
            if (e.key.repeat || (unsigned)e.key.scancode >= SDL_SCANCODE_COUNT) continue;
            v->keys[e.key.scancode] = e.type == SDL_EVENT_KEY_DOWN;
            if (e.type == SDL_EVENT_KEY_DOWN && e.key.scancode == SDL_SCANCODE_ESCAPE)
                v->quit = true;
            if (e.type == SDL_EVENT_KEY_DOWN && e.key.scancode == SDL_SCANCODE_F11)
                SDL_SetWindowFullscreen(v->win, !(SDL_GetWindowFlags(v->win) & SDL_WINDOW_FULLSCREEN));
        } else if (e.type == SDL_EVENT_WINDOW_FOCUS_LOST) {
            SDL_memset(v->keys, 0, sizeof v->keys);
        } else if (e.type == SDL_EVENT_GAMEPAD_ADDED && !v->pad && (v->flags & SDL_INIT_GAMEPAD)) {
            v->pad = SDL_OpenGamepad(e.gdevice.which);
        } else if (e.type == SDL_EVENT_GAMEPAD_REMOVED && v->pad &&
                   e.gdevice.which == SDL_GetGamepadID(v->pad)) {
            SDL_CloseGamepad(v->pad);
            v->pad = NULL;
        }
    }
    return !v->quit;
}

uint32_t r43_sdl_buttons(const r43_sdl *v) {
    return (keyboard(v->keys) | gamepad(v->pad)) << 16;
}

bool r43_sdl_fast_forward(const r43_sdl *v) {
    return v->keys[SDL_SCANCODE_TAB];
}

int r43_sdl_audio_queued(const r43_sdl *v) {
    return v->stream ? SDL_GetAudioStreamQueued(v->stream) : 0;
}

static bool clear_sound(r43_sdl *v) {
    if (!v->stream) return true;
    if (v->playing && !SDL_PauseAudioStreamDevice(v->stream)) return false;
    v->playing = false;
    return SDL_ClearAudioStream(v->stream);
}

bool r43_sdl_audio(r43_sdl *v, const uint8_t *pcm, uint32_t bytes, uint32_t hz) {
    if (!pcm || !bytes || bytes > 0x3fff8 || (bytes & 3) || !hz || hz > 192000)
        return SDL_SetError("Invalid stereo DMA buffer");
    if (r43_sdl_fast_forward(v)) return clear_sound(v);
    if (!(v->flags & SDL_INIT_AUDIO)) {
        if (!SDL_InitSubSystem(SDL_INIT_AUDIO)) return false;
        v->flags |= SDL_INIT_AUDIO;
    }
    if (v->rate != hz || !v->stream) {
        if (v->stream) SDL_DestroyAudioStream(v->stream);
        SDL_AudioSpec input = {SDL_AUDIO_S16BE, 2, (int)hz};
        v->stream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &input, NULL, NULL);
        if (!v->stream) return false;
        v->playing = false;
        v->rate = hz;
    }
    /* Prebuffer 60 ms to cover host scheduling and irregular draw intervals.
     * Never let an unpaced replay build up more than 150 ms plus one DMA. */
    int queued = r43_sdl_audio_queued(v);
    if (queued < 0) return false;
    if ((uint32_t)queued > hz * 4 * 150 / 1000) {
        if (!clear_sound(v)) return false;
        queued = 0;
    }
    /* Steer wall-clock pacing gently against device drift. This only moves
     * the next host deadline. Guest clocks and sample pitch stay unchanged. */
    if (v->playing && v->due) {
        Sint64 queued_ns = (Sint64)queued * 1000000000 / (hz * 4);
        Sint64 adjust = (queued_ns - 60000000) / 16;
        adjust = SDL_clamp(adjust, -1500000, 1500000);
        if (v->due > 1500000) v->due = (Uint64)((Sint64)v->due + adjust);
    }
    if (!SDL_PutAudioStreamData(v->stream, pcm, (int)bytes)) return false;
    if (!v->playing && (uint32_t)queued + bytes >= hz * 4 * 60 / 1000) {
        if (!SDL_ResumeAudioStreamDevice(v->stream)) return false;
        v->playing = true;
    }
    return true;
}

/* Compare the renderer's last 1:1 output with all five-bit channels in RDRAM. */
static bool readback(SDL_Renderer *renderer, const Uint8 *src, int tex_w, int tex_h) {
    SDL_Surface *result = SDL_RenderReadPixels(renderer, NULL);
    if (!result) return 0;
    int ok = result->w == tex_w && result->h == tex_h;
    for (int y = 0; ok && y < tex_h; ++y) {
        for (int x = 0; x < tex_w; ++x, src += 2) {
            Uint8 r, g, b;
            Uint16 word = (Uint16)(src[0] << 8 | src[1]);
            if (!SDL_ReadSurfacePixel(result, x, y, &r, &g, &b, NULL) ||
                (r >> 3) != (word >> 11) || (g >> 3) != ((word >> 6) & 31) ||
                (b >> 3) != ((word >> 1) & 31)) {
                ok = 0;
                break;
            }
        }
    }
    SDL_DestroySurface(result);
    if (!ok) SDL_SetError("Renderer readback disagrees with the guest framebuffer");
    return ok;
}

bool r43_sdl_present(r43_sdl *v, const n64 *s, const n64_display *d, bool verify) {
    if (!s || !s->cpu.ram || !d || !d->frames) return SDL_SetError("Missing completed frame");
    int w = (int)d->width, h = (int)d->height;
    if (w < 1 || h < 1 || w > 4096 || h > 4096 ||
        (uint64_t)d->address + 2ull * w * h > s->cpu.ram_size)
        return SDL_SetError("Invalid framebuffer dimensions");
    if (!v->screen || w != v->tex_w || h != v->tex_h) {
        if (v->screen) SDL_DestroyTexture(v->screen);
        v->screen = SDL_CreateTexture(v->renderer, SDL_PIXELFORMAT_RGBA5551, SDL_TEXTUREACCESS_STREAMING, w, h);
        if (!v->screen || !SDL_SetTextureBlendMode(v->screen, SDL_BLENDMODE_NONE) ||
            !SDL_SetTextureScaleMode(v->screen, SDL_SCALEMODE_NEAREST) ||
            !SDL_SetRenderLogicalPresentation(v->renderer, w, h, SDL_LOGICAL_PRESENTATION_LETTERBOX))
            return 0;
        v->tex_w = w;
        v->tex_h = h;
    }
    const Uint8 *src = s->cpu.ram + d->address;
    void *pixels;
    int pitch;
    if (!SDL_LockTexture(v->screen, NULL, &pixels, &pitch)) return 0;
    for (int y = 0; y < h; ++y) {
        Uint16 *row = (Uint16 *)((Uint8 *)pixels + y * pitch);
        const Uint8 *in = src + 2 * w * y;
        for (int x = 0; x < w; ++x, in += 2) row[x] = (Uint16)(in[0] << 8 | in[1] | 1);
    }
    SDL_UnlockTexture(v->screen);
    if (!SDL_RenderClear(v->renderer) || !SDL_RenderTexture(v->renderer, v->screen, NULL, NULL)) return 0;
    if (verify && !readback(v->renderer, src, w, h)) return false;
    return SDL_RenderPresent(v->renderer);
}

void r43_sdl_pace(r43_sdl *v, uint32_t fields, uint32_t hz) {
    Uint64 now = SDL_GetTicksNS();
    /* Catch up by at most four fields after a slow host frame. */
    if (!hz || !v->due || r43_sdl_fast_forward(v) ||
        now > v->due + 4000000000ull / hz || fields - v->last_field > 4)
        v->due = now;
    else
        v->due += ((Uint64)(fields - v->last_field) * 1000000000u) / hz;
    v->last_field = fields;
    if (v->due > now) SDL_DelayNS(v->due - now);
}
