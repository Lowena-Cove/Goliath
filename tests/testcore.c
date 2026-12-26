/* Deterministic libretro core used to test goliath-retro end to end.
 * Draws solid red, counts frames into save RAM. TESTCORE_HW=1 uses OpenGL. */
#include <stdlib.h>
#include <string.h>
#include "libretro.h"
static retro_environment_t env;
static retro_video_refresh_t video;
static retro_audio_sample_batch_t audio;
static retro_input_poll_t poll_;
static uint32_t fb[64 * 48];
static unsigned char sram[4];
static int hwmode;
static struct retro_hw_render_callback hw;
static void (*clearcolor)(float, float, float, float);
static void (*clear)(unsigned);
static void (*bindfb)(unsigned, unsigned);
static void reset_ctx(void) {
    *(void **)&clearcolor = (void *)hw.get_proc_address("glClearColor");
    *(void **)&clear = (void *)hw.get_proc_address("glClear");
    *(void **)&bindfb = (void *)hw.get_proc_address("glBindFramebuffer");
}
void retro_set_environment(retro_environment_t e) { env = e; }
void retro_set_video_refresh(retro_video_refresh_t v) { video = v; }
void retro_set_audio_sample(retro_audio_sample_t a) { (void)a; }
void retro_set_audio_sample_batch(retro_audio_sample_batch_t a) { audio = a; }
void retro_set_input_poll(retro_input_poll_t p) { poll_ = p; }
void retro_set_input_state(retro_input_state_t s) { (void)s; }
void retro_init(void) { hwmode = getenv("TESTCORE_HW") != NULL; }
void retro_deinit(void) {}
unsigned retro_api_version(void) { return RETRO_API_VERSION; }
void retro_get_system_info(struct retro_system_info *i) {
    memset(i, 0, sizeof *i);
    i->library_name = "goliath-testcore";
    i->library_version = "1";
    i->valid_extensions = "nes";
}
void retro_get_system_av_info(struct retro_system_av_info *a) {
    memset(a, 0, sizeof *a);
    a->geometry.base_width = a->geometry.max_width = 64;
    a->geometry.base_height = a->geometry.max_height = 48;
    a->timing.fps = 60; a->timing.sample_rate = 48000;
}
void retro_set_controller_port_device(unsigned p, unsigned d) { (void)p; (void)d; }
void retro_reset(void) {}
void retro_run(void) {
    static int16_t silence[800 * 2];
    int i;
    poll_();
    sram[0]++;
    audio(silence, 800);
    if (hwmode) {
        bindfb(0x8D40, (unsigned)hw.get_current_framebuffer());
        clearcolor(1, 0, 0, 1);
        clear(0x4000);
        video(RETRO_HW_FRAME_BUFFER_VALID, 64, 48, 0);
        return;
    }
    for (i = 0; i < 64 * 48; i++) fb[i] = 0xffff0000u;
    video(fb, 64, 48, 64 * 4);
}
size_t retro_serialize_size(void) { return sizeof sram; }
bool retro_serialize(void *d, size_t n) { if (n < sizeof sram) return false; memcpy(d, sram, sizeof sram); return true; }
bool retro_unserialize(const void *d, size_t n) { if (n < sizeof sram) return false; memcpy(sram, d, sizeof sram); return true; }
void retro_cheat_reset(void) {}
void retro_cheat_set(unsigned i, bool e, const char *c) { (void)i; (void)e; (void)c; }
bool retro_load_game(const struct retro_game_info *g) {
    enum retro_pixel_format f = RETRO_PIXEL_FORMAT_XRGB8888;
    if (!g || !g->data) return false;
    if (hwmode) {
        hw.context_type = RETRO_HW_CONTEXT_OPENGL;
        hw.context_reset = reset_ctx;
        hw.bottom_left_origin = true;
        if (!env(RETRO_ENVIRONMENT_SET_HW_RENDER, &hw)) return false;
    }
    return env(RETRO_ENVIRONMENT_SET_PIXEL_FORMAT, &f);
}
bool retro_load_game_special(unsigned t, const struct retro_game_info *i, size_t n) { (void)t; (void)i; (void)n; return false; }
void retro_unload_game(void) {}
unsigned retro_get_region(void) { return RETRO_REGION_NTSC; }
void *retro_get_memory_data(unsigned id) { return id == RETRO_MEMORY_SAVE_RAM ? sram : NULL; }
size_t retro_get_memory_size(unsigned id) { return id == RETRO_MEMORY_SAVE_RAM ? sizeof sram : 0; }
