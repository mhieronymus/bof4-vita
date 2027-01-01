// QEMU user-mode test for the cross-built Vita recompiler. No disc needed.
// The Linux process supplies memory and libc, not the Vita SDK services.
#include "bof.h"
#include <assert.h>
#include <ctype.h>
#include <libretro.h>
#include <pthread.h>
#include <stdlib.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include "libpcsxcore/new_dynarec/linkage_offsets.h"
#ifdef NDEBUG
#error Tests require assertions
#endif

extern unsigned psxRegs[];
extern void ari64_execute_block(unsigned *, int);
extern void new_dynarec_clear_full(void);
extern int _newlib_vm_size_user;
static void *vm;
static uint8_t *ram;
unsigned char _ctype_[257];
long vita_sysconf(int name) { return 4096; } // newlib _SC_PAGESIZE
// Vita newlib and ARM Linux musl have different stat and off_t layouts.
// The core reads the file type and length. All test disc tracks fit in 2 GiB.
static int copy_stat(int result, struct stat *st, uint32_t *out) {
    if (result) return result;
    memset(out, 0, 40);
    out[1] = st->st_mode;
    out[4] = st->st_size;
    return 0;
}
int vita_stat(const char *path, uint32_t *out) {
    struct stat st;
    return copy_stat(stat(path,&st), &st, out);
}
int vita_fstat(int fd, uint32_t *out) {
    struct stat st;
    return copy_stat(fstat(fd,&st), &st, out);
}
int *__errno(void) { static int err; return &err; }
int getVMBlock(void) { return 1; }
int sceKernelGetMemBlockBase(int id, void **base) { *base = vm; return 0; }
int sceKernelOpenVMDomain(void) { return 0; }
int sceKernelSyncVMDomain(int id, void *start, size_t len) {
    __builtin___clear_cache(start, (char *)start + len);
    return 0;
}

// Exercise the Vita build's actual asynchronous renderer and rthreads
// code. Only the kernel primitives are replaced, for one joinable worker.
static pthread_t worker;
static int (*entry)(unsigned,void *);
static void *arg;
static unsigned started;
static void *thread_main(void *unused) {
    entry(sizeof arg,&arg);
    return NULL;
}
int sceKernelCreateThread(const char *name,int (*fn)(unsigned,void *),int prio,
                          unsigned stack,unsigned attr,int mask,void *opt) {
    assert(!entry);
    entry = fn;
    return 2;
}
int sceKernelStartThread(int id,unsigned size,void *data) {
    assert(size == sizeof arg);
    memcpy(&arg,data,size);
    started++;
    return -pthread_create(&worker,NULL,thread_main,NULL);
}
int sceKernelWaitThreadEnd(int id,int *status,unsigned *timeout) {
    return -pthread_join(worker,NULL);
}
int sceKernelDeleteThread(int id) { entry = NULL; return 0; }
int sceKernelExitDeleteThread(int status) { abort(); }
int sceKernelGetThreadCurrentPriority(void) { return 100; }
int sceKernelGetThreadId(void) { return pthread_equal(pthread_self(),worker) ? 2 : 1; }
int sceKernelChangeThreadPriority(int id,int p) { return 0; }
typedef pthread_mutex_t *Lock;
typedef struct { pthread_cond_t cv; Lock lock; } *Cond;
int sceKernelCreateLwMutex(Lock *m,const char *name,int attr,int count,void *opt) {
    *m = malloc(sizeof **m);
    return -pthread_mutex_init(*m,NULL);
}
int sceKernelDeleteLwMutex(Lock *m) {
    assert(!pthread_mutex_destroy(*m));
    free(*m);
    return 0;
}
int sceKernelLockLwMutex(Lock *m,int n,void *timeout) { return -pthread_mutex_lock(*m); }
int sceKernelTryLockLwMutex(Lock *m,int n) { return -pthread_mutex_trylock(*m); }
int sceKernelUnlockLwMutex(Lock *m,int n) { return -pthread_mutex_unlock(*m); }
int sceKernelCreateLwCond(Cond *c,const char *name,int attr,Lock *m,void *opt) {
    *c = malloc(sizeof **c);
    (*c)->lock = *m;
    return -pthread_cond_init(&(*c)->cv,NULL);
}
int sceKernelDeleteLwCond(Cond *c) {
    assert(!pthread_cond_destroy(&(*c)->cv));
    free(*c);
    return 0;
}
int sceKernelWaitLwCond(Cond *c,void *timeout) {
    return -pthread_cond_wait(&(*c)->cv,(*c)->lock);
}
int sceKernelSignalLwCond(Cond *c) { return -pthread_cond_signal(&(*c)->cv); }
int sceKernelSignalLwCondAll(Cond *c) { return -pthread_cond_broadcast(&(*c)->cv); }

static unsigned frame, pictures;
static void log_message(enum retro_log_level level, const char *fmt, ...) {
    if (level == RETRO_LOG_DEBUG || (frame && level < RETRO_LOG_WARN)) return;
    va_list ap;
    va_start(ap,fmt);
    vfprintf(stderr,fmt,ap);
    va_end(ap);
}
static bool env(unsigned cmd, void *data) {
    switch (cmd) {
    case RETRO_ENVIRONMENT_GET_LOG_INTERFACE:
        ((struct retro_log_callback *)data)->log = log_message;
        return true;
    case RETRO_ENVIRONMENT_GET_SAVE_DIRECTORY:
    case RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY:
        *(const char **)data = "build/arm-save";
        return true;
    case RETRO_ENVIRONMENT_GET_CAN_DUPE: *(bool *)data = true; return true;
    case RETRO_ENVIRONMENT_SET_PIXEL_FORMAT:
        return *(enum retro_pixel_format *)data == RETRO_PIXEL_FORMAT_RGB565;
    case RETRO_ENVIRONMENT_GET_VARIABLE: {
        struct retro_variable *v = data;
        if (strstr(v->key,"memcard")) v->value = "serial";
        else if (!strcmp(v->key,"pcsx_rearmed_neon_enhancement_enable") ||
                 !strcmp(v->key,"pcsx_rearmed_gpu_thread_rendering") ||
                 !strcmp(v->key,"pcsx_rearmed_drc")) v->value = "enabled";
        else if (!strcmp(v->key,"pcsx_rearmed_dithering")) v->value = "disabled";
        else return false;
        return true;
    }
    default: return false;
    }
}
static void video(const void *src, unsigned w, unsigned h, size_t pitch) {
    if (!src) return;
    assert(w && h && w<=1024 && h<=544 && pitch>=w*2);
    pictures++;
    if (frame % 200 == 0) {
        printf("Frame %u: %ux%u\n",frame,w,h);
        fflush(stdout);
    }
}
static unsigned samples;
static size_t sound(const int16_t *d, size_t n) {
    samples += n;
    return n;
}
static void poll(void) {}
static int16_t input(unsigned p, unsigned d, unsigned i, unsigned id) {
    return p == 0 && d == RETRO_DEVICE_JOYPAD && frame%35 < 6 &&
           id == (frame < 950 ? RETRO_DEVICE_ID_JOYPAD_START : RETRO_DEVICE_ID_JOYPAD_B);
}

static unsigned execute(unsigned pc, unsigned value) {
    unsigned *ip = &psxRegs[(LO_PC-LO_psxRegs)/4];
    psxRegs[2] = value;
    psxRegs[31] = 0x80080000;
    *ip = pc;
    for (int i = 0; i < 8 && *ip != psxRegs[31]; i++)
        ari64_execute_block(psxRegs, 0);
    assert(*ip == psxRegs[31]);
    return psxRegs[2];
}

static void program(unsigned pc, unsigned first) {
    // Test function: one instruction, jr ra, nop.
    unsigned words[] = {first, 0x03e00008, 0};
    memcpy(ram + (pc & 0x1fffff), words, sizeof words);
}

int main(int argc, char **argv) {
    // Keep the code cache well outside ARM's +/-32 MiB branch range,
    // as on the Vita (app 0x81012000, cache 0x8a200000 in the crash dump).
    vm = mmap((void *)0x8a200000, _newlib_vm_size_user, PROT_READ|PROT_WRITE|PROT_EXEC,
              MAP_ANONYMOUS|MAP_PRIVATE, -1, 0);
    assert(vm != MAP_FAILED);
    // Reused VM pages on a Vita may still contain nonzero addresses.
    // The branch target table occupies the end of the last page.
    memset((uint8_t *)vm + _newlib_vm_size_user - 4096,0xa5,4096);
    assert((uintptr_t)vm > (uintptr_t)ari64_execute_block + 0x2000000u);
    defaults();
    for (int c=0; c<256; c++)
        _ctype_[1+c] = !!isupper(c) | (!!islower(c)<<1) | (!!isdigit(c)<<2) |
                       (!!isspace(c)<<3) | (!!ispunct(c)<<4) | (!!iscntrl(c)<<5) |
                       (!!isxdigit(c)<<6) | (!!isblank(c)<<7);
    retro_set_environment(env);
    retro_set_video_refresh(video);
    retro_set_audio_sample_batch(sound);
    retro_set_input_state(input);
    retro_set_input_poll(poll);
    retro_init();
    ram = retro_get_memory_data(RETRO_MEMORY_SYSTEM_RAM);
    assert(ram);
    if (argc == 2) {
        struct retro_game_info disc = {.path=argv[1]};
        assert(retro_load_game(&disc));
        for (frame=0;frame<1800;frame++) {
            follow_mode(ram);
            retro_run();
        }
        assert(started && pictures > 100 && ram[ENGINE_SLOT] == 15);
        assert(bof_cutscene && !bof_expand_scene && !border.x && !border.y);
        printf("ARM: first field reached, %u video frames\n",pictures);
        // The sand flier uses the same script flags as the later camp.
        // Repeatedly switch timing in a live core. The first interval
        // after a change was scheduled at the preceding vblank.
        for (int pass=0; pass<4; pass++) {
            selection[SCENE_FPS] = pass & 1;
            unsigned ticks = selection[SCENE_FPS] ? 60 : 50;
            for (unsigned i=0; i<=ticks; i++,frame++) {
                follow_mode(ram);
                assert(bof_scene_30 == !!selection[SCENE_FPS]);
                __atomic_store_n(&bof_economy,prefer_native_rendering(),__ATOMIC_RELAXED);
                if (i==1) samples = 0;
                retro_run();
            }
            assert(samples >= 44098 && samples <= 44102);
        }
        puts("ARM: PAL script timing changes kept 44.1 kHz audio");
        retro_unload_game();
        retro_deinit();
        return 0;
    }
    selection[VIEW] = WIDE;
    // A single non-stack store calls the code invalidation helper on ARM.
    // The opening BSS clear in SLES-03552 takes this path before the logo.
    program(0x80136da0,0xac800000); // sw zero,0(a0)
    psxRegs[4] = 0x80179ea0;
    ram[0x179ea0] = 123;
    assert(execute(0x80136da0, 7) == 7 && ram[0x179ea0] == 0);
    // Also take the conditional call by overwriting a compiled function.
    program(0x80030080,0x2402000b);
    assert(execute(0x80030080, 3) == 11);
    psxRegs[4] = 0x80030080;
    assert(execute(0x80136da0, 7) == 7);
    assert(execute(0x80030080, 3) == 3);
    program(ENCOUNTER_CHECK,0x24020001); // li v0,1
    program(BTLEND_INIT,0x24420005); // addiu v0,v0,5
    program(0x80143b84,0x24420010); // addiu v0,v0,16
    ram[ENGINE_SLOT] = 15;
    psxRegs[4] = 0x80010000;
    ram[STEPS_LEFT] = 20;
    selection[ENCOUNTERS] = 2;
    assert(execute(ENCOUNTER_CHECK, 99) == 0);
    assert(execute(ENCOUNTER_CHECK, 99) == 1);
    ram[ENGINE_SLOT] = 0x35;
    ram[SCREEN_STATE] = 4;
    ram[EXP_TOTAL] = 10;
    selection[EXP] = 2;
    assert(execute(BTLEND_INIT, 20) == 25);
    assert(ram[EXP_TOTAL] == 30);
    assert(execute(0x80143b84, 0) == 68);
    selection[VIEW] = VITA_FULL;
    new_dynarec_clear_full();
    assert(execute(0x80143b84, 0) == 96);
    assert(select_disc("SLES03552"));
    program(0x80141504,0x24420010);
    new_dynarec_clear_full();
    assert(execute(0x80141504, 0) == 96);
    ram[0x112050] = 2;
    follow_mode(ram);
    uint8_t *scratch = (uint8_t *)psxRegs[(LO_psxRegs_ptrs-LO_psxRegs)/4+3];
    program(0x80140fcc,0x24420005);
    program(0x8014115c,0x24420006);
    scratch[0x88] = 10;
    scratch[0x8a] = 8;
    assert(execute(0x80140fcc, 0) == 5);
    assert(scratch[0x88] == 15 && scratch[0x8a] == 12);
    scratch[0x88] = 22;
    assert(execute(0x8014115c, 0) == 6);
    assert(scratch[0x88] == 31);
    ram[0x11a19e] = 4;
    ram[0x11b748] = 7;
    assert(execute(BTLEND_INIT, 20) == 25);
    assert(ram[0x11b748] == 21 && ram[EXP_TOTAL] == 30);
    puts("Vita ARM: far calls, code invalidation, encounters, rewards and bounds passed");
    return 0;
}
