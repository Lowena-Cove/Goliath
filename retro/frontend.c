/* goliath-retro: minimal libretro frontend (SDL2). Software and OpenGL cores,
 * audio, keyboard + gamepad, battery saves, save states. */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <SDL.h>
#include "libretro.h"
#include "goliath/goliath.h"

#define MAXOPT 512
#define GL_FRAMEBUFFER 0x8D40
#define GL_READ_FRAMEBUFFER 0x8CA8
#define GL_DRAW_FRAMEBUFFER 0x8CA9
#define GL_RENDERBUFFER 0x8D41
#define GL_TEXTURE_2D 0x0DE1
#define GL_COLOR_ATTACHMENT0 0x8CE0
#define GL_DEPTH_STENCIL_ATTACHMENT 0x821A
#define GL_DEPTH24_STENCIL8 0x88F0
#define GL_RGBA 0x1908
#define GL_UNSIGNED_BYTE 0x1401
#define GL_COLOR_BUFFER_BIT 0x4000
#define GL_NEAREST 0x2600

static struct {
    void *so;
    void (*set_environment)(retro_environment_t);
    void (*set_video_refresh)(retro_video_refresh_t);
    void (*set_audio_sample)(retro_audio_sample_t);
    void (*set_audio_sample_batch)(retro_audio_sample_batch_t);
    void (*set_input_poll)(retro_input_poll_t);
    void (*set_input_state)(retro_input_state_t);
    void (*init)(void);
    void (*deinit)(void);
    unsigned (*api_version)(void);
    void (*get_system_info)(struct retro_system_info *);
    void (*get_system_av_info)(struct retro_system_av_info *);
    void (*set_controller_port_device)(unsigned, unsigned);
    void (*run)(void);
    size_t (*serialize_size)(void);
    bool (*serialize)(void *, size_t);
    bool (*unserialize)(const void *, size_t);
    bool (*load_game)(const struct retro_game_info *);
    void (*unload_game)(void);
    void *(*get_memory_data)(unsigned);
    size_t (*get_memory_size)(unsigned);
} core;

static SDL_Window *win;
static SDL_Renderer *ren;
static SDL_Texture *tex;
static SDL_AudioDeviceID audio;
static SDL_GameController *pad[4];
static enum retro_pixel_format pixfmt = RETRO_PIXEL_FORMAT_0RGB1555;
static unsigned tex_w, tex_h, last_w, last_h, frames_drawn;
static float aspect;
static char sysdir[4096] = ".", savedir[4096] = ".";
static struct { char *key, *val; int user; } opts[MAXOPT];
static int nopts;
static const char *shot_path;
static gol_conf conf;
static SDL_Scancode keymap[16], key_save, key_load, key_quit;
static int padmap[16], trigger[16];
static int want_shot, running = 1;

/* HW rendering */
static struct retro_hw_render_callback hw;
static int use_hw;
static SDL_GLContext gl;
static unsigned fbo, fbo_tex, fbo_depth, fbo_w, fbo_h;
static struct {
    void (*GenFramebuffers)(int, unsigned *);
    void (*BindFramebuffer)(unsigned, unsigned);
    void (*GenTextures)(int, unsigned *);
    void (*BindTexture)(unsigned, unsigned);
    void (*TexImage2D)(unsigned, int, int, int, int, int, unsigned, unsigned, const void *);
    void (*FramebufferTexture2D)(unsigned, unsigned, unsigned, unsigned, int);
    void (*GenRenderbuffers)(int, unsigned *);
    void (*BindRenderbuffer)(unsigned, unsigned);
    void (*RenderbufferStorage)(unsigned, unsigned, int, int);
    void (*FramebufferRenderbuffer)(unsigned, unsigned, unsigned, unsigned);
    void (*BlitFramebuffer)(int, int, int, int, int, int, int, int, unsigned, unsigned);
    void (*ReadPixels)(int, int, int, int, unsigned, unsigned, void *);
    void (*ClearColor)(float, float, float, float);
    void (*Clear)(unsigned);
} g;

static void fail(const char *what, const char *detail) {
    fprintf(stderr, "goliath-retro: %s: %s\n", what, detail ? detail : "");
    exit(1);
}

static void set_opt(const char *k, const char *v, int user) {
    int i;
    for (i = 0; i < nopts; i++)
        if (!strcmp(opts[i].key, k)) {
            if (user || !opts[i].user) { SDL_free(opts[i].val); opts[i].val = SDL_strdup(v); opts[i].user |= user; }
            return;
        }
    if (nopts < MAXOPT) {
        opts[nopts].key = SDL_strdup(k);
        opts[nopts].val = SDL_strdup(v);
        opts[nopts++].user = user;
    }
}

static void core_log(enum retro_log_level level, const char *f, ...) {
    va_list a;
    if (level < RETRO_LOG_WARN) return;
    va_start(a, f);
    vfprintf(stderr, f, a);
    va_end(a);
}

static uintptr_t get_fbo(void) { return fbo; }
static retro_proc_address_t get_proc(const char *sym) {
    return (retro_proc_address_t)SDL_GL_GetProcAddress(sym);
}

static bool environment(unsigned cmd, void *data) {
    switch (cmd) {
    case RETRO_ENVIRONMENT_GET_CAN_DUPE: *(bool *)data = true; return true;
    case RETRO_ENVIRONMENT_SET_PIXEL_FORMAT:
        pixfmt = *(const enum retro_pixel_format *)data;
        return pixfmt <= RETRO_PIXEL_FORMAT_RGB565;
    case RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY: *(const char **)data = sysdir; return true;
    case RETRO_ENVIRONMENT_GET_SAVE_DIRECTORY: *(const char **)data = savedir; return true;
    case RETRO_ENVIRONMENT_GET_LOG_INTERFACE:
        ((struct retro_log_callback *)data)->log = core_log;
        return true;
    case RETRO_ENVIRONMENT_SET_VARIABLES: {
        const struct retro_variable *v = data;
        for (; v && v->key; v++) {
            /* "Description; default|other|..." */
            const char *s = v->value ? strchr(v->value, ';') : NULL;
            char def[256];
            size_t n;
            if (!s) continue;
            for (s++; *s == ' '; s++) {}
            n = strcspn(s, "|");
            if (n >= sizeof def) n = sizeof def - 1;
            memcpy(def, s, n); def[n] = 0;
            set_opt(v->key, def, 0);
        }
        return true;
    }
    case RETRO_ENVIRONMENT_GET_VARIABLE: {
        struct retro_variable *v = data;
        int i;
        v->value = NULL;
        for (i = 0; i < nopts; i++)
            if (!strcmp(opts[i].key, v->key)) { v->value = opts[i].val; return true; }
        return false;
    }
    case RETRO_ENVIRONMENT_GET_VARIABLE_UPDATE: *(bool *)data = false; return true;
    case RETRO_ENVIRONMENT_SET_GEOMETRY:
        aspect = ((const struct retro_game_geometry *)data)->aspect_ratio;
        return true;
    case RETRO_ENVIRONMENT_SET_HW_RENDER: {
        struct retro_hw_render_callback *cb = data;
        switch (cb->context_type) {
        case RETRO_HW_CONTEXT_OPENGL: case RETRO_HW_CONTEXT_OPENGL_CORE:
        case RETRO_HW_CONTEXT_OPENGLES2: case RETRO_HW_CONTEXT_OPENGLES3: break;
        default: return false;
        }
        cb->get_current_framebuffer = get_fbo;
        cb->get_proc_address = get_proc;
        hw = *cb;
        use_hw = 1;
        return true;
    }
    case RETRO_ENVIRONMENT_SHUTDOWN: running = 0; return true;
    default: return false;
    }
}

#define GLSYM(n) do { *(void **)&g.n = SDL_GL_GetProcAddress("gl" #n); \
    if (!g.n) fail("missing OpenGL function", "gl" #n); } while (0)
static void hw_init(const struct retro_game_geometry *geo) {
    GLSYM(GenFramebuffers); GLSYM(BindFramebuffer); GLSYM(GenTextures); GLSYM(BindTexture);
    GLSYM(TexImage2D); GLSYM(FramebufferTexture2D); GLSYM(GenRenderbuffers);
    GLSYM(BindRenderbuffer); GLSYM(RenderbufferStorage); GLSYM(FramebufferRenderbuffer);
    GLSYM(BlitFramebuffer); GLSYM(ReadPixels); GLSYM(ClearColor); GLSYM(Clear);
    fbo_w = geo->max_width; fbo_h = geo->max_height;
    g.GenFramebuffers(1, &fbo);
    g.BindFramebuffer(GL_FRAMEBUFFER, fbo);
    g.GenTextures(1, &fbo_tex);
    g.BindTexture(GL_TEXTURE_2D, fbo_tex);
    g.TexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, (int)fbo_w, (int)fbo_h, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    g.FramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, fbo_tex, 0);
    if (hw.depth) {
        g.GenRenderbuffers(1, &fbo_depth);
        g.BindRenderbuffer(GL_RENDERBUFFER, fbo_depth);
        g.RenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH24_STENCIL8, (int)fbo_w, (int)fbo_h);
        g.FramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, fbo_depth);
    }
    hw.context_reset();
}

/* Largest rectangle with the core's aspect ratio inside the window. */
static SDL_Rect fit(int ww, int wh, unsigned w, unsigned h) {
    float a = aspect > 0 ? aspect : (h ? (float)w / (float)h : 4.0f / 3.0f);
    SDL_Rect r;
    r.w = ww; r.h = (int)((float)ww / a);
    if (r.h > wh) { r.h = wh; r.w = (int)((float)wh * a); }
    r.x = (ww - r.w) / 2; r.y = (wh - r.h) / 2;
    return r;
}

static void save_bmp(const void *px, unsigned w, unsigned h, int pitch, Uint32 format) {
    SDL_Surface *s = SDL_CreateRGBSurfaceWithFormatFrom((void *)px, (int)w, (int)h,
                        SDL_BITSPERPIXEL(format), pitch, format);
    if (!s || SDL_SaveBMP(s, shot_path)) fprintf(stderr, "goliath-retro: screenshot: %s\n", SDL_GetError());
    SDL_FreeSurface(s);
}

static void video_refresh(const void *data, unsigned w, unsigned h, size_t pitch) {
    Uint32 f = pixfmt == RETRO_PIXEL_FORMAT_XRGB8888 ? SDL_PIXELFORMAT_ARGB8888 :
               pixfmt == RETRO_PIXEL_FORMAT_RGB565 ? SDL_PIXELFORMAT_RGB565 :
               SDL_PIXELFORMAT_ARGB1555;
    SDL_Rect src, dst;
    int ww, wh;
    if (w) { last_w = w; last_h = h; }
    if (data) frames_drawn++;
    if (use_hw) {
        SDL_GL_GetDrawableSize(win, &ww, &wh);
        if (data == RETRO_HW_FRAME_BUFFER_VALID && want_shot) {
            unsigned char *px = malloc((size_t)w * h * 4), *row = malloc((size_t)w * 4);
            unsigned y;
            if (px && row) {
                g.BindFramebuffer(GL_FRAMEBUFFER, fbo);
                g.ReadPixels(0, 0, (int)w, (int)h, GL_RGBA, GL_UNSIGNED_BYTE, px);
                if (hw.bottom_left_origin)
                    for (y = 0; y < h / 2; y++) {
                        memcpy(row, px + y * w * 4, w * 4);
                        memcpy(px + y * w * 4, px + (h - 1 - y) * w * 4, w * 4);
                        memcpy(px + (h - 1 - y) * w * 4, row, w * 4);
                    }
                save_bmp(px, w, h, (int)w * 4, SDL_PIXELFORMAT_ABGR8888);
                want_shot = 0;
            }
            free(px); free(row);
        }
        g.BindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
        g.ClearColor(0, 0, 0, 1);
        g.Clear(GL_COLOR_BUFFER_BIT);
        g.BindFramebuffer(GL_READ_FRAMEBUFFER, fbo);
        dst = fit(ww, wh, last_w, last_h);
        g.BlitFramebuffer(0, hw.bottom_left_origin ? 0 : (int)last_h, (int)last_w,
                          hw.bottom_left_origin ? (int)last_h : 0,
                          dst.x, dst.y, dst.x + dst.w, dst.y + dst.h, GL_COLOR_BUFFER_BIT, GL_NEAREST);
        SDL_GL_SwapWindow(win);
        g.BindFramebuffer(GL_FRAMEBUFFER, fbo);
        return;
    }
    if (data) {
        if (!tex || w > tex_w || h > tex_h) {
            if (tex) SDL_DestroyTexture(tex);
            tex = SDL_CreateTexture(ren, f, SDL_TEXTUREACCESS_STREAMING, (int)w, (int)h);
            if (!tex) fail("texture", SDL_GetError());
            tex_w = w; tex_h = h;
        }
        src.x = src.y = 0; src.w = (int)w; src.h = (int)h;
        SDL_UpdateTexture(tex, &src, data, (int)pitch);
        if (want_shot) { save_bmp(data, w, h, (int)pitch, f); want_shot = 0; }
    }
    if (!tex) return;
    SDL_GetRendererOutputSize(ren, &ww, &wh);
    src.x = src.y = 0; src.w = (int)last_w; src.h = (int)last_h;
    dst = fit(ww, wh, last_w, last_h);
    SDL_RenderClear(ren);
    SDL_RenderCopy(ren, tex, &src, &dst);
    SDL_RenderPresent(ren);
}

static size_t audio_batch(const int16_t *data, size_t frames) {
    if (audio) SDL_QueueAudio(audio, data, (Uint32)(frames * 4));
    return frames;
}
static void audio_sample(int16_t l, int16_t r) {
    int16_t s[2];
    s[0] = l; s[1] = r;
    audio_batch(s, 1);
}
static void input_poll(void) {}

static SDL_Scancode bound_key(const char *name) {
    char v[64];
    SDL_Scancode s;
    if (!gol_conf_get(&conf, "retro.keys", name, v, sizeof v)) return SDL_SCANCODE_UNKNOWN;
    s = SDL_GetScancodeFromName(v);
    if (s == SDL_SCANCODE_UNKNOWN) fprintf(stderr, "goliath-retro: unknown key '%s'\n", v);
    return s;
}
static void load_bindings(void) {
    static const char *const names[16] = {"b", "y", "select", "start", "up", "down",
        "left", "right", "a", "x", "l", "r", "l2", "r2", "l3", "r3"};
    int i;
    for (i = 0; i < 16; i++) {
        char v[32];
        keymap[i] = bound_key(names[i]);
        padmap[i] = -1;
        trigger[i] = -1;
        if (gol_conf_get(&conf, "retro.pad", names[i], v, sizeof v)) {
            padmap[i] = (int)SDL_GameControllerGetButtonFromString(v);
            if (padmap[i] < 0) trigger[i] = (int)SDL_GameControllerGetAxisFromString(v);
        }
    }
    key_save = bound_key("save_state");
    key_load = bound_key("load_state");
    key_quit = bound_key("quit");
}
static int16_t joypad(unsigned port, unsigned id) {
    const Uint8 *k = SDL_GetKeyboardState(NULL);
    if (id >= 16) return 0;
    if (port == 0 && keymap[id] && k[keymap[id]]) return 1;
    if (pad[port] && padmap[id] >= 0 &&
        SDL_GameControllerGetButton(pad[port], (SDL_GameControllerButton)padmap[id])) return 1;
    if (pad[port] && trigger[id] >= 0 &&
        SDL_GameControllerGetAxis(pad[port], (SDL_GameControllerAxis)trigger[id]) > 16384) return 1;
    return 0;
}
static int16_t input_state(unsigned port, unsigned device, unsigned index, unsigned id) {
    if (port >= 4) return 0;
    if ((device & RETRO_DEVICE_MASK) == RETRO_DEVICE_JOYPAD) return joypad(port, id);
    if ((device & RETRO_DEVICE_MASK) == RETRO_DEVICE_ANALOG && pad[port] && index < 2 && id < 2)
        return SDL_GameControllerGetAxis(pad[port], (SDL_GameControllerAxis)(index * 2 + id));
    return 0;
}

static void load_core(const char *path) {
    core.so = SDL_LoadObject(path);
    if (!core.so) fail("cannot load core", SDL_GetError());
#define SYM(n) do { *(void **)&core.n = SDL_LoadFunction(core.so, "retro_" #n); \
    if (!core.n) fail("core is missing", "retro_" #n); } while (0)
    SYM(set_environment); SYM(set_video_refresh); SYM(set_audio_sample);
    SYM(set_audio_sample_batch); SYM(set_input_poll); SYM(set_input_state);
    SYM(init); SYM(deinit); SYM(api_version); SYM(get_system_info); SYM(get_system_av_info);
    SYM(set_controller_port_device); SYM(run); SYM(serialize_size); SYM(serialize);
    SYM(unserialize); SYM(load_game); SYM(unload_game); SYM(get_memory_data);
    SYM(get_memory_size);
    if (core.api_version() != RETRO_API_VERSION) fail("unsupported libretro API version", path);
}

static void *read_file(const char *path, size_t *n) {
    void *d = SDL_LoadFile(path, n);
    return d;
}
static int write_file(const char *path, const void *d, size_t n) {
    SDL_RWops *f = SDL_RWFromFile(path, "wb");
    int ok;
    if (!f) return -1;
    ok = SDL_RWwrite(f, d, 1, n) == n;
    return SDL_RWclose(f) || !ok ? -1 : 0;
}
static void sram(const char *path, int save) {
    void *mem = core.get_memory_data(RETRO_MEMORY_SAVE_RAM);
    size_t n = core.get_memory_size(RETRO_MEMORY_SAVE_RAM), got = 0;
    if (!mem || !n) return;
    if (save) {
        if (write_file(path, mem, n)) fprintf(stderr, "goliath-retro: cannot write %s\n", path);
    } else {
        void *d = read_file(path, &got);
        if (d) memcpy(mem, d, got < n ? got : n);
        SDL_free(d);
    }
}
static void state(const char *path, int save) {
    size_t n = core.serialize_size(), got = 0;
    void *d;
    if (!n) return;
    if (save) {
        d = malloc(n);
        if (d && core.serialize(d, n) && !write_file(path, d, n))
            fprintf(stderr, "state saved: %s\n", path);
        free(d);
    } else {
        d = read_file(path, &got);
        if (d && core.unserialize(d, got)) fprintf(stderr, "state loaded: %s\n", path);
        SDL_free(d);
    }
}

static void usage(void) {
    fputs("usage: goliath-retro --core CORE [--frames N] [--screenshot F.bmp]\n"
          "                     [--fullscreen] [--option key=value] [--save-dir D]\n"
          "                     [--system-dir D] [--config F.ini]... ROM\n"
          "bindings: [retro.keys] / [retro.pad] in the files given with --config\n", stderr);
    exit(2);
}

int main(int argc, char **argv) {
    const char *corepath = NULL, *rom = NULL, *base;
    char srm[8192], st[8192], *pref;
    long max_frames = 0, n = 0;
    int scale = 3;
    int i, full = 0, save_set = 0, sys_set = 0;
    struct retro_system_info si;
    struct retro_system_av_info av;
    struct retro_game_info gi;
    void *data = NULL;
    size_t size = 0;
    double next, period;

    for (i = 1; i < argc; i++) {
        const char *a = argv[i], *v = i + 1 < argc ? argv[i + 1] : NULL;
        if (!strcmp(a, "--core") && v) corepath = argv[++i];
        else if (!strcmp(a, "--frames") && v) max_frames = atol(argv[++i]);
        else if (!strcmp(a, "--screenshot") && v) shot_path = argv[++i];
        else if (!strcmp(a, "--fullscreen")) full = 1;
        else if (!strcmp(a, "--config") && v) {
            /* later files override earlier ones; a missing file is fine */
            size_t len = 0;
            char *text = SDL_LoadFile(argv[++i], &len);
            if (text) gol_conf_add(&conf, text, len);
        }
        else if (!strcmp(a, "--save-dir") && v) { SDL_strlcpy(savedir, argv[++i], sizeof savedir); save_set = 1; }
        else if (!strcmp(a, "--system-dir") && v) { SDL_strlcpy(sysdir, argv[++i], sizeof sysdir); sys_set = 1; }
        else if (!strcmp(a, "--option") && v) {
            char *k = SDL_strdup(argv[++i]), *eq = strchr(k, '=');
            if (!eq) usage();
            *eq = 0;
            set_opt(k, eq + 1, 1);
            SDL_free(k);
        } else if (a[0] == '-') usage();
        else rom = a;
    }
    if (!corepath || !rom) usage();
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_EVENTS)) fail("SDL", SDL_GetError());
    if (SDL_InitSubSystem(SDL_INIT_AUDIO)) fprintf(stderr, "goliath-retro: no audio: %s\n", SDL_GetError());
    SDL_InitSubSystem(SDL_INIT_GAMECONTROLLER);
    if ((pref = SDL_GetPrefPath("goliath", "retro"))) {
        if (!save_set) SDL_strlcpy(savedir, pref, sizeof savedir);
        if (!sys_set) SDL_strlcpy(sysdir, pref, sizeof sysdir);
        SDL_free(pref);
    }

    load_bindings();
    {
        char v[16];
        if (gol_conf_get(&conf, "retro.video", "scale", v, sizeof v)) scale = atoi(v);
        if (scale < 1 || scale > 16) scale = 1;
    }
    load_core(corepath);
    core.set_environment(environment);
    core.init();
    core.set_video_refresh(video_refresh);
    core.set_audio_sample(audio_sample);
    core.set_audio_sample_batch(audio_batch);
    core.set_input_poll(input_poll);
    core.set_input_state(input_state);

    memset(&si, 0, sizeof si);
    core.get_system_info(&si);
    memset(&gi, 0, sizeof gi);
    gi.path = rom;
    if (!si.need_fullpath) {
        data = read_file(rom, &size);
        if (!data) fail("cannot read ROM", SDL_GetError());
        gi.data = data;
        gi.size = size;
    }
    if (!core.load_game(&gi)) fail("core rejected the game", rom);
    memset(&av, 0, sizeof av);
    core.get_system_av_info(&av);
    aspect = av.geometry.aspect_ratio;

    if (use_hw) {
        int es = hw.context_type == RETRO_HW_CONTEXT_OPENGLES2 || hw.context_type == RETRO_HW_CONTEXT_OPENGLES3;
        if (es) SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
        else if (hw.context_type == RETRO_HW_CONTEXT_OPENGL_CORE)
            SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
        if (hw.version_major) {
            SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, (int)hw.version_major);
            SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, (int)hw.version_minor);
        }
    }
    win = SDL_CreateWindow(si.library_name ? si.library_name : "goliath-retro",
            SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
            (int)av.geometry.base_width * scale, (int)av.geometry.base_height * scale,
            SDL_WINDOW_RESIZABLE | (use_hw ? SDL_WINDOW_OPENGL : 0) |
            (full ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0));
    if (!win) fail("window", SDL_GetError());
    if (use_hw) {
        if (!(gl = SDL_GL_CreateContext(win))) fail("OpenGL context", SDL_GetError());
        SDL_GL_SetSwapInterval(0);
        hw_init(&av.geometry);
    } else {
        ren = SDL_CreateRenderer(win, -1, 0);
        if (!ren) fail("renderer", SDL_GetError());
    }
    if (av.timing.sample_rate > 0) {
        SDL_AudioSpec want;
        memset(&want, 0, sizeof want);
        want.freq = (int)(av.timing.sample_rate + 0.5);
        want.format = AUDIO_S16SYS;
        want.channels = 2;
        want.samples = 1024;
        audio = SDL_OpenAudioDevice(NULL, 0, &want, NULL, 0);
        if (audio) SDL_PauseAudioDevice(audio, 0);
    }

    for (base = rom + strlen(rom); base > rom && base[-1] != '/' && base[-1] != '\\'; base--) {}
    SDL_snprintf(srm, sizeof srm, "%s/%s.srm", savedir, base);
    SDL_snprintf(st, sizeof st, "%s/%s.state", savedir, base);
    sram(srm, 0);

    period = 1000.0 / (av.timing.fps > 1 ? av.timing.fps : 60.0);
    next = (double)SDL_GetTicks();
    while (running) {
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_QUIT) running = 0;
            else if (e.type == SDL_CONTROLLERDEVICEADDED) {
                for (i = 0; i < 4 && pad[i]; i++) {}
                if (i < 4) pad[i] = SDL_GameControllerOpen(e.cdevice.which);
            } else if (e.type == SDL_CONTROLLERDEVICEREMOVED) {
                for (i = 0; i < 4; i++)
                    if (pad[i] && SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(pad[i])) == e.cdevice.which) {
                        SDL_GameControllerClose(pad[i]);
                        pad[i] = NULL;
                    }
            } else if (e.type == SDL_KEYDOWN) {
                if (e.key.keysym.scancode == key_quit) running = 0;
                else if (e.key.keysym.scancode == key_save) state(st, 1);
                else if (e.key.keysym.scancode == key_load) state(st, 0);
            }
        }
        if (!running) break;
        if (shot_path && max_frames && n == max_frames - 1) want_shot = 1;
        core.run();
        if (max_frames && ++n >= max_frames) break;
        next += period;
        {
            double now = (double)SDL_GetTicks();
            if (next > now) SDL_Delay((Uint32)(next - now));
            else if (now - next > 250) next = now;
        }
        /* never let queued audio grow into audible latency */
        if (audio && SDL_GetQueuedAudioSize(audio) > (Uint32)(av.timing.sample_rate * 4 / 5))
            SDL_ClearQueuedAudio(audio);
    }
    if (max_frames) printf("frames_run=%ld frames_drawn=%u size=%ux%u\n", n, frames_drawn, last_w, last_h);
    sram(srm, 1);
    core.unload_game();
    core.deinit();
    SDL_free(data);
    if (audio) SDL_CloseAudioDevice(audio);
    if (use_hw) SDL_GL_DeleteContext(gl);
    SDL_Quit();
    return 0;
}
