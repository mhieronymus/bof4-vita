// SPDX-License-Identifier: MIT
#include "bof.h"
#include "audio.h"
#include "pacing.h"
#include <libretro.h>
#include <SDL.h>
#include <psp2/ctrl.h>
#include <psp2/touch.h>
#include <psp2/io/stat.h>
#include <psp2/kernel/processmgr.h>
#include <psp2/kernel/sysmem.h>
#include <psp2/kernel/threadmgr.h>
#include <psp2/power.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#define ROOT "ux0:data/bof4"
#define CONFIG ROOT "/options.txt"
#define DISC ROOT "/Breath of Fire IV.cue"

int _newlib_heap_size_user = 128 * 1024 * 1024;
extern int _newlib_vm_size_user;
static SceUID code_block;
// Recent VitaSDK versions leave the VM allocation to the application.
int getVMBlock(void) { return code_block; }
extern void new_dynarec_clear_full(void);

static SDL_Renderer *renderer;
static SDL_Texture *texture;
static SDL_Texture *previous, *spare;
static uint64_t picture_time, deadline;
static unsigned output, picture_span, source_ticks;
static bool history;
static SceUID work, done, worker;
static bool stopping, loaded, invalidate_code;
static struct {
    const void *src;
    unsigned w, h;
    size_t pitch;
} pending;
static void *mapped;
static int stride;
static SDL_AudioDeviceID audio;
static AudioBuffer buffer;
static unsigned queued, underruns;
static bool playing;
static unsigned width, height, pad;
static int rate = 1;
static bool changed, dirty, cinematic, swirl;
static int zoom_y = -1;
static FILE *boot_log;

static void log_boot(enum retro_log_level level, const char *fmt, ...) {
    if (!boot_log || level == RETRO_LOG_DEBUG) return;
    va_list ap;
    va_start(ap, fmt);
    vfprintf(boot_log, fmt, ap);
    va_end(ap);
    fflush(boot_log);
}

static bool environment(unsigned cmd, void *data) {
    switch (cmd) {
    case RETRO_ENVIRONMENT_GET_LOG_INTERFACE:
        ((struct retro_log_callback *)data)->log = log_boot;
        return true;
    case RETRO_ENVIRONMENT_GET_SAVE_DIRECTORY:
    case RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY:
        *(const char **)data = ROOT;
        return true;
    case RETRO_ENVIRONMENT_GET_CAN_DUPE:
        *(bool *)data = true;
        return true;
    case RETRO_ENVIRONMENT_SET_PIXEL_FORMAT:
        return *(enum retro_pixel_format *)data == RETRO_PIXEL_FORMAT_RGB565;
    case RETRO_ENVIRONMENT_GET_CURRENT_SOFTWARE_FRAMEBUFFER: {
        // GXM exposes the streaming texture's actual pixel memory. Let
        // PCSX convert into it, saving a second full-frame copy. Use the
        // core's fallback on startup and whenever the size changes.
        struct retro_framebuffer *fb = data;
        if (!mapped || fb->width != width || fb->height != height) return false;
        fb->data = mapped;
        fb->pitch = stride;
        fb->format = RETRO_PIXEL_FORMAT_RGB565;
        return true;
    }
    case RETRO_ENVIRONMENT_GET_VARIABLE_UPDATE:
        *(bool *)data = changed;
        changed = false;
        return true;
    case RETRO_ENVIRONMENT_GET_VARIABLE: {
        struct retro_variable *v = data;
        const char *key = v->key;
        if (!strcmp(key,"pcsx_rearmed_memcard1") || !strcmp(key,"pcsx_rearmed_memcard2"))
            v->value = "serial";
        else if (!strcmp(key,"pcsx_rearmed_neon_enhancement_enable") ||
                 !strcmp(key,"pcsx_rearmed_gpu_thread_rendering") ||
                 !strcmp(key,"pcsx_rearmed_drc"))
            v->value = "enabled";
        else if (!strcmp(key,"pcsx_rearmed_frameskip_type"))
            v->value = rate > 1 ? "fixed_interval" : "disabled";
        else if (!strcmp(key,"pcsx_rearmed_frameskip_interval"))
            v->value = rate >= 4 ? "3" : rate == 2 ? "1" : "2";
        else if (!strcmp(key,"pcsx_rearmed_dithering"))
            v->value = "disabled";
        else return false;
        return true;
    }
    default: return false;
    }
}

static void video(const void *src, unsigned w, unsigned h, size_t pitch) {
    pending.src = src;
    pending.w = w;
    pending.h = h;
    pending.pitch = pitch;
}

static void discard_history(void) {
    SDL_DestroyTexture(previous);
    SDL_DestroyTexture(spare);
    previous = spare = NULL;
    history = false;
    picture_span = source_ticks = 0;
}

static void set_filter(SDL_Texture *t) {
    if (t) SDL_SetTextureScaleMode(t,setting(ANTIALIAS) ? SDL_ScaleModeLinear :
                                                          SDL_ScaleModeNearest);
}

static SDL_Texture *new_texture(void) {
    SDL_Texture *t = SDL_CreateTexture(renderer,SDL_PIXELFORMAT_RGB565,
                                       SDL_TEXTUREACCESS_STREAMING,width,height);
    set_filter(t);
    return t;
}

static void prepare_video(void) {
    pending.src = NULL;
    if (!texture) return;
    if (output && !spare) spare = new_texture();
    SDL_Texture *dest = output ? spare : texture;
    if (dest && SDL_LockTexture(dest,NULL,&mapped,&stride)) mapped = NULL;
}

// All texture operations stay on the SDL thread. PCSX writes only to the
// unused third texture while the two completed pictures can be displayed.
static void finish_video(unsigned tick_us) {
    const void *src = pending.src;
    unsigned w = pending.w, h = pending.h;
    bool direct = src && src == mapped;
    SDL_Texture *dest = output ? spare : texture;
    if (mapped) {
        SDL_UnlockTexture(dest);
        mapped = NULL;
    }
    if (source_ticks < 10) source_ticks++;
    if (!src || !w || !h || w > 1024 || h > 544) return;
    bool transition = bof_swirl && (w == 848 || w == 960) && h >= 480;
    bool bars = !transition && !bof_unmasked &&
                (direct ? bof_cinematic : letterboxed(src,w,h,pending.pitch));
    int crop_y = transition ? -1 : bof_zoom_y;
    if (w != width || h != height || !texture) {
        discard_history();
        SDL_DestroyTexture(texture);
        width = w;
        height = h;
        dest = texture = new_texture();
    }
    if (!dest || (!direct && SDL_UpdateTexture(dest,NULL,src,pending.pitch))) return;
    history = output && dest == spare && bars == cinematic && crop_y == zoom_y &&
              transition == swirl && ((w >= 640 && h >= 480) ||
                                      (bof_scene_30 && w == 320 && h == 240) ||
                                      (bof_unmasked && w == 480 && h == 272));
    if (output && dest == spare) {
        spare = previous;
        previous = texture;
        texture = dest;
    }
    picture_time = sceKernelGetProcessTimeWide();
    picture_span = source_ticks*tick_us;
    source_ticks = 0;
    cinematic = bars;
    zoom_y = crop_y;
    swirl = transition;
    dirty = true;
}

static void sample_picture(SDL_Texture *t, const SDL_Rect *crop, SDL_FRect dst,
                           unsigned alpha, float offset) {
    if (!alpha) return;
    dst.x += offset;
    dst.y += offset;
    SDL_SetTextureBlendMode(t,alpha == 255 ? SDL_BLENDMODE_NONE : SDL_BLENDMODE_BLEND);
    SDL_SetTextureAlphaMod(t,alpha);
    SDL_RenderCopyF(renderer,t,crop,&dst);
}

static void draw_picture(SDL_Texture *t, const SDL_Rect *crop, SDL_FRect dst,
                         unsigned alpha) {
    // At 1:1, linear filtering alone samples exact texel centers. Average
    // two symmetric, slightly offset bilinear samples on the Vita GPU.
    // Resized views already interpolate neighboring texels during scaling.
    if (setting(ANTIALIAS) && !crop && width == 960 && height == 544) {
        sample_picture(t,crop,dst,first_sample_alpha(alpha),-0.1875f);
        sample_picture(t,crop,dst,alpha/2,0.1875f);
    } else sample_picture(t,crop,dst,alpha,0);
}

static void draw_game(unsigned alpha) {
    SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255);
    SDL_RenderClear(renderer);
    if (!texture) return;
    bool expanded = width == 848 || width == 960 || (width == 480 && height == 272);
    int w = zoom_y >= 0 || (!cinematic && expanded) ? 960 : 726;
    SDL_Rect original = {((int)width-640)/2, ((int)height-480)/2, 640, 480};
    // The rotating feedback image has no scenery outside the PS1 page.
    // Inset far enough to avoid its uncovered corners at maximum rotation.
    SDL_Rect spin = {((int)width-560)/2, ((int)height-318)/2, 560, 318};
    SDL_FRect dst = {(960-w)/2, 0, w, 544};
    SDL_Rect closeup = {0, zoom_y, width, (width*544+480)/960};
    const SDL_Rect *crop = swirl ? &spin : zoom_y >= 0 ? &closeup : cinematic ? &original : NULL;
    if (alpha < 255) draw_picture(previous,crop,dst,255);
    draw_picture(texture,crop,dst,alpha);
}

static void playback(void *unused, Uint8 *dst, int bytes) {
    (void)unused;
    play_audio(&buffer, dst, bytes/4);
}

static void reset_audio(void) {
    if (!audio) return;
    SDL_LockAudioDevice(audio);
    buffer.queued = buffer.head = queued = 0;
    buffer.playing = playing = false;
    SDL_UnlockAudioDevice(audio);
}

static size_t sound(const int16_t *samples, size_t n) {
    if (!audio || rate != 1) return n;
    size_t sent = 0;
    while (sent < n) {
        SDL_LockAudioDevice(audio);
        sent += enqueue(&buffer, samples + 2*sent, n-sent);
        SDL_UnlockAudioDevice(audio);
        if (sent < n) sceKernelDelayThread(2000);
    }
    return n;
}

static void audio_status(void) {
    if (!audio || rate != 1) return;
    SDL_LockAudioDevice(audio);
    playing = buffer.playing;
    queued = buffer.queued;
    underruns = buffer.underruns;
    SDL_UnlockAudioDevice(audio);
}

static void poll(void) {}

static int16_t input(unsigned port, unsigned device, unsigned index, unsigned id) {
    (void)index;
    static const unsigned buttons[] = {
        SCE_CTRL_CROSS, SCE_CTRL_SQUARE, SCE_CTRL_SELECT, SCE_CTRL_START,
        SCE_CTRL_UP, SCE_CTRL_DOWN, SCE_CTRL_LEFT, SCE_CTRL_RIGHT,
        SCE_CTRL_CIRCLE, SCE_CTRL_TRIANGLE, SCE_CTRL_LTRIGGER, SCE_CTRL_RTRIGGER,
        1u<<28, 1u<<29
    };
    return !port && device == RETRO_DEVICE_JOYPAD && id < 14 && (pad & buttons[id]);
}

static void controls(SceCtrlData *c) {
    sceCtrlPeekBufferPositive(0, c, 1);
    pad = c->buttons;
    if (c->lx < 64) pad |= SCE_CTRL_LEFT;
    if (c->lx > 192) pad |= SCE_CTRL_RIGHT;
    if (c->ly < 64) pad |= SCE_CTRL_UP;
    if (c->ly > 192) pad |= SCE_CTRL_DOWN;
    SceTouchData t;
    if (sceTouchPeek(SCE_TOUCH_PORT_FRONT, &t, 1) > 0) {
        for (unsigned i = 0; i < t.reportNum; i++)
            pad |= t.report[i].x < 960 ? 1u<<28 : 1u<<29;
    }
}

// Five columns per glyph, low bit at the top. Draw the menu without
// depending on installed system fonts or extracting game artwork.
static const char alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789:./%+-";
static const uint8_t font[][5] = {
    {126,9,9,9,126},{127,73,73,73,54},{62,65,65,65,34},{127,65,65,34,28},
    {127,73,73,73,65},{127,9,9,9,1},{62,65,73,73,122},{127,8,8,8,127},
    {65,65,127,65,65},{32,64,65,63,1},{127,8,20,34,65},{127,64,64,64,64},
    {127,2,12,2,127},{127,4,8,16,127},{62,65,65,65,62},{127,9,9,9,6},
    {62,65,81,33,94},{127,9,25,41,70},{38,73,73,73,50},{1,1,127,1,1},
    {63,64,64,64,63},{31,32,64,32,31},{127,32,24,32,127},{99,20,8,20,99},
    {3,4,120,4,3},{97,81,73,69,67},{62,81,73,69,62},{0,66,127,64,0},
    {98,81,73,73,70},{34,65,73,73,54},{24,20,18,127,16},{39,69,69,69,57},
    {62,73,73,73,50},{1,113,9,5,3},{54,73,73,73,54},{38,73,73,73,62},
    {0,0,36,0,0},{0,0,64,0,0},{64,32,16,8,4},{99,19,8,100,99},
    {8,8,62,8,8},{8,8,8,8,8}
};

static void box(int x, int y, int w, int h, unsigned rgb) {
    SDL_Rect r = {x,y,w,h};
    SDL_SetRenderDrawColor(renderer, rgb>>16, rgb>>8, rgb, 255);
    SDL_RenderFillRect(renderer, &r);
}

static void text(int x, int y, int scale, const char *s, unsigned rgb) {
    SDL_Rect dots[256];
    unsigned n = 0;
    SDL_SetRenderDrawColor(renderer, rgb>>16, rgb>>8, rgb, 255);
    for (; *s; s++, x+=6*scale) {
        const char *p = strchr(alphabet, SDL_toupper(*s));
        if (!p) continue;
        for (int i = 0; i < 5; i++)
            for (int j = 0; j < 7; j++)
                if (font[p-alphabet][i] & (1<<j)) {
                    dots[n++] = (SDL_Rect){x+i*scale, y+j*scale, scale, scale};
                    if (n == 256) {
                        SDL_RenderFillRects(renderer, dots, n);
                        n = 0;
                    }
                }
    }
    if (n) SDL_RenderFillRects(renderer, dots, n);
}

typedef struct {
    uint64_t start;
    unsigned emulated_us, pictures, fps, percent, presents, out_fps;
} Meter;

static void draw_meter(const Meter *m) {
    if (!setting(SHOW_FPS)) return;
    char line[64];
    snprintf(line,sizeof line,"%u FPS  %u%%",m->fps,m->percent);
    if (output)
        snprintf(line,sizeof line,"%u GAME %u OUT %u%%",m->fps,m->out_fps,m->percent);
    if (rate > 1)
        snprintf(line+strlen(line),sizeof line-strlen(line),"  %dX",rate);
    bool detail = setting(SHOW_FPS) == 2;
    box(6,6,detail ? 282 : 16+12*strlen(line),detail ? 48 : 26,0x08131e);
    text(14,12,2,line,m->percent >= 95 ? 0x9ff5bc : 0xffcd83);
    if (detail) {
        snprintf(line,sizeof line,"AUDIO %u MS  GAPS %u",queued*1000/44100,underruns);
        text(14,34,2,rate > 1 ? "AUDIO MUTED" : !audio ? "NO AUDIO" : line,0xffffff);
    }
}

static bool events(void) {
    SDL_Event e;
    while (SDL_PollEvent(&e))
        if (e.type == SDL_QUIT) return false;
    return true;
}

static void message(const char *msg) {
    draw_game(255);
    box(62,159,836,226,0x102338);
    box(62,159,836,4,0xe9bb70);
    text(100,204,3,msg,0xffdd9b);
    text(100,270,2,DISC,0xffffff);
    text(100,318,2,"EU SLES-03552 OR US SLUS-01324  /  CUE AND BOTH TRACKS",0x9cdbda);
    SDL_RenderPresent(renderer);
}

static bool menu(void) {
    int cursor = 0, old_view = setting(VIEW), old_steady = setting(STEADY);
    unsigned prev = pad;
    bool failed = false;
    reset_audio();
    while (events()) {
        SceCtrlData c = {0};
        controls(&c);
        unsigned press = pad & ~prev;
        prev = pad;
        if (press & SCE_CTRL_UP) cursor = (cursor+OPTION_COUNT-1)%OPTION_COUNT;
        if (press & SCE_CTRL_DOWN) cursor = (cursor+1)%OPTION_COUNT;
        int n = options[cursor].count;
        if (press & SCE_CTRL_LEFT) selection[cursor] = (selection[cursor]+n-1)%n;
        if (press & SCE_CTRL_RIGHT) selection[cursor] = (selection[cursor]+1)%n;
        if (press & SCE_CTRL_TRIANGLE) defaults();
        if (press & (SCE_CTRL_CROSS | SCE_CTRL_CIRCLE)) {
            if (failed || save_options(CONFIG)) {
                if (old_view != setting(VIEW) || old_steady != setting(STEADY))
                    invalidate_code = true;
                // The other two textures are discarded on resume.
                set_filter(texture);
                while (pad & (SCE_CTRL_CROSS | SCE_CTRL_CIRCLE)) {
                    sceKernelDelayThread(10000);
                    controls(&c);
                }
                dirty = true;
                return true;
            }
            failed = true;
        }
        SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255);
        SDL_RenderClear(renderer);
        box(86,44,788,456,0x0e2032);
        box(86,44,788,4,0xeabd73);
        text(126,69,4,"BOF IV  /  OPTIONS",0xffdc9e);
        for (int i = 0; i < OPTION_COUNT; i++) {
            int y = 111+i*26;
            if (i == cursor) box(108,y-2,744,25,0x205261);
            text(126,y,3,options[i].name,0xf6f3eb);
            const char *value = options[i].labels[selection[i]];
            text(828-18*(int)strlen(value),y,3,value,i == cursor ? 0xffdc9e : 0x9cdbda);
        }
        text(126,433,2,failed ? "SAVE FAILED   /   X TO CONTINUE" :
             "LEFT / RIGHT  CHANGE     TRIANGLE  DEFAULTS     X  RESUME",0x9cdbda);
        text(126,461,2,"HOLD RIGHT STICK RIGHT TO FAST FORWARD",0xeabd73);
        SDL_RenderPresent(renderer);
        sceKernelDelayThread(16000);
    }
    return false;
}

static int emulate(SceSize size, void *args) {
    (void)size;
    (void)args;
    // Vita's JIT memory belongs to the allocating thread. Keep allocation,
    // compilation, block linking, invalidation and teardown on this thread
    // for every output mode, including fast forward.
    code_block = sceKernelAllocMemBlockForVM("bof4", _newlib_vm_size_user);
    if (code_block <= 0) {
        log_boot(RETRO_LOG_ERROR, "VM allocation failed: %x\n", code_block);
        sceKernelSignalSema(done,1);
        return 1;
    }
    retro_set_environment(environment);
    retro_set_video_refresh(video);
    retro_set_audio_sample_batch(sound);
    retro_set_input_poll(poll);
    retro_set_input_state(input);
    retro_init();
    struct retro_game_info disc = {.path = DISC};
    loaded = retro_load_game(&disc);
    log_boot(RETRO_LOG_INFO, "Load %s: %s\n", DISC, loaded ? "ok" : "failed");
    sceKernelSignalSema(done,1);
    while (loaded && !sceKernelWaitSema(work,1,NULL)) {
        if (stopping) break;
        if (invalidate_code) {
            new_dynarec_clear_full();
            invalidate_code = false;
        }
        retro_run();
        sceKernelSignalSema(done,1);
    }
    if (loaded) retro_unload_game();
    retro_deinit();
    sceKernelCloseVMDomain();
    sceKernelFreeMemBlockForVM(code_block);
    return 0;
}

static void start_worker(void) {
    work = sceKernelCreateSema("bof-run",0,0,1,NULL);
    done = sceKernelCreateSema("bof-done",0,0,1,NULL);
    if (work < 0 || done < 0) return;
    worker = sceKernelCreateThread("bof-core",emulate,0x10000100,2*1024*1024,0,0,NULL);
    if (worker > 0) {
        if (sceKernelStartThread(worker,0,NULL) < 0) {
            sceKernelDeleteThread(worker);
            worker = 0;
        } else sceKernelWaitSema(done,1,NULL);
    }
}

static void stop_worker(void) {
    if (worker > 0) {
        stopping = true;
        sceKernelSignalSema(work,1);
        sceKernelWaitThreadEnd(worker,NULL,NULL);
        sceKernelDeleteThread(worker);
    }
    if (work >= 0) sceKernelDeleteSema(work);
    if (done >= 0) sceKernelDeleteSema(done);
}

// Service presentation deadlines both while a tick runs and while the
// audio clock is pacing the next tick. Never submit two ticks at once.
static void wait_output(Meter *m, uint64_t until, bool running) {
    for (;;) {
        uint64_t now = sceKernelGetProcessTimeWide();
        if (now >= deadline) {
            if (texture) {
                unsigned alpha = history ? mix_weight(now-picture_time,picture_span,output) : 255;
                draw_game(alpha);
                draw_meter(m);
                SDL_RenderPresent(renderer);
                m->presents++;
                dirty = false;
            }
            deadline = next_output(deadline,now,output);
            continue;
        }
        SceUInt delay = deadline-now;
        if (running) {
            if (!sceKernelWaitSema(done,1,&delay)) return;
        } else {
            if (now >= until) return;
            if (until-now < delay) delay = until-now;
            sceKernelDelayThread(delay);
        }
    }
}

static int run(SceSize size, void *args) {
    (void)size;
    (void)args;
    sceIoMkdir("ux0:data", 0777);
    sceIoMkdir(ROOT, 0777);
    boot_log = fopen(ROOT "/boot.log", "w");
    log_boot(RETRO_LOG_INFO, "BoF IV Vita 0.9\n");
    scePowerSetArmClockFrequency(444);
    scePowerSetBusClockFrequency(222);
    defaults();
    load_options(CONFIG);
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO)) {
        log_boot(RETRO_LOG_ERROR, "SDL init: %s\n", SDL_GetError());
        return 1;
    }
    SDL_Window *window = SDL_CreateWindow("BoF IV",0,0,960,544,0);
    renderer = SDL_CreateRenderer(window,-1,SDL_RENDERER_ACCELERATED);
    if (!renderer) {
        log_boot(RETRO_LOG_ERROR, "SDL renderer: %s\n", SDL_GetError());
        return 1;
    }
    sceCtrlSetSamplingMode(SCE_CTRL_MODE_ANALOG);
    sceTouchSetSamplingState(SCE_TOUCH_PORT_FRONT, SCE_TOUCH_SAMPLING_STATE_START);
    // Keep the system's pic0.png splash until the first frame or a load error.
    start_worker();
    if (!loaded) {
        message(worker <= 0 ? "CANNOT START CORE" :
                code_block <= 0 ? "CANNOT RESERVE VM MEMORY" : "CANNOT LOAD DISC");
        while (events()) {
            SceCtrlData c = {0};
            controls(&c);
            if (pad & SCE_CTRL_CIRCLE) break;
            sceKernelDelayThread(30000);
        }
    } else {
        SDL_AudioSpec want = {.freq=44100,.format=AUDIO_S16SYS,.channels=2,
                              .samples=512,.callback=playback};
        audio = SDL_OpenAudioDevice(NULL,0,&want,NULL,0);
        if (audio) SDL_PauseAudioDevice(audio,0);
        else log_boot(RETRO_LOG_WARN, "SDL audio: %s\n",SDL_GetError());
        uint8_t *ram = retro_get_memory_data(RETRO_MEMORY_SYSTEM_RAM);
        struct retro_system_av_info av;
        retro_get_system_av_info(&av);
        unsigned disc_us = (unsigned)(1000000.0/av.timing.fps + 0.5);
        log_boot(RETRO_LOG_INFO,"CPU %d MHz, bus %d MHz, frame %u us, audio %u\n",
                 scePowerGetArmClockFrequency(),scePowerGetBusClockFrequency(),disc_us,audio);
        uint64_t next = 0, present = 0;
        uint64_t recover_until = 0;
        Meter meter = {0};
        unsigned startup_frames = 0;
        bool held = false;
        while (events()) {
            SceCtrlData c = {0};
            controls(&c);
            unsigned chord = SCE_CTRL_START | SCE_CTRL_SELECT;
            bool open = (pad & chord) == chord || c.ry < 40;
            if (open && !held) {
                if (!menu()) break;
                next = 0;
                held = true;
                continue;
            }
            held = open;
            if (open) pad &= ~chord;
            enum Transition transition = follow_mode(ram);
            unsigned frame_us = bof_scene_30 ? 16667 : disc_us;
            int target = speed(c.rx > 210);
            if (target != rate) {
                rate = target;
                changed = true;
                reset_audio();
                next = 0;
            }
            if (!next) {
                discard_history();
                output = rate == 1 ? setting(OUTPUT_FPS) : 0;
                next = sceKernelGetProcessTimeWide();
                deadline = next;
                meter = (Meter){.start=next};
            }
            unsigned gaps = underruns;
            audio_status();
            // Keep the full VRAM pass for feedback effects. If the audio
            // reserve falls, reuse that pass for the center of the image
            // for a few seconds instead of dropping GPU command lists.
            if (rate == 1 && (gaps != underruns || (playing && queued < LOW)))
                recover_until = next + 4000000;
            __atomic_store_n(&bof_economy, prefer_native_rendering() || rate > 1 ||
                             next < recover_until, __ATOMIC_RELAXED);
            prepare_video();
            sceKernelSignalSema(work,1);
            if (output) wait_output(&meter,0,true);
            else sceKernelWaitSema(done,1,NULL);
            finish_video(frame_us);
            if (output && pending.src) meter.pictures++;
            if (boot_log) {
                startup_frames++;
                if (startup_frames == 1 || startup_frames == 300)
                    log_boot(RETRO_LOG_INFO,"Frame %u: %ux%u\n",startup_frames,width,height);
                if (startup_frames == 300) {
                    fclose(boot_log);
                    boot_log = NULL;
                }
            }
            uint64_t now = sceKernelGetProcessTimeWide();
            meter.emulated_us += frame_us;
            uint64_t elapsed = now - meter.start;
            bool refresh = elapsed >= 1000000;
            if (refresh) {
                meter.fps = (meter.pictures*1000000ULL + elapsed/2)/elapsed;
                meter.out_fps = (meter.presents*1000000ULL + elapsed/2)/elapsed;
                meter.percent = (meter.emulated_us*100ULL + elapsed/2)/elapsed;
                log_boot(RETRO_LOG_INFO,"%u fps %u%% audio %u gaps %u\n",
                         meter.fps,meter.percent,queued,underruns);
                meter.start = now;
                meter.emulated_us = meter.pictures = meter.presents = 0;
            }
            if (!output && ((dirty && (rate == 1 || now >= present + 16000)) ||
                (refresh && setting(SHOW_FPS)))) {
                draw_game(255);
                draw_meter(&meter);
                SDL_RenderPresent(renderer);
                present = now;
                if (dirty) meter.pictures++;
                dirty = false;
            }
            now = sceKernelGetProcessTimeWide();
            next += frame_us/rate;
            // Correct clock drift slowly. Fall behind only for a bounded
            // interval, and run without waits when audio needs refilling.
            if (rate == 1 && audio) {
                if (!playing || queued < LOW) {
                    next = now;
                    continue;
                }
                int target_frames = transition == FIRST_FIELD ? LOAD_TARGET :
                    transition == APPROACHING_BATTLE ? BATTLE_TARGET : TARGET;
                next += audio_correction(queued,target_frames);
            }
            if (now > next+33333) next = now;
            if (output) wait_output(&meter,next,false);
            else if (next > now) sceKernelDelayThread(next-now);
        }
        discard_history();
    }
    stop_worker();
    if (audio) SDL_CloseAudioDevice(audio);
    if (boot_log) {
        fclose(boot_log);
        boot_log = NULL;
    }
    SDL_DestroyTexture(texture);
    SDL_DestroyRenderer(renderer);
    SDL_DestroyWindow(window);
    SDL_Quit();
    return 0;
}

int main(void) {
    // The ARM recompiler needs a larger stack than the default entry thread.
    SceUID thread = sceKernelCreateThread("bof4", run, 0x10000100, 2*1024*1024, 0, 0, NULL);
    if (thread < 0 || sceKernelStartThread(thread, 0, NULL) < 0) return 1;
    int status = 1;
    sceKernelWaitThreadEnd(thread, &status, NULL);
    sceKernelDeleteThread(thread);
    return status;
}
