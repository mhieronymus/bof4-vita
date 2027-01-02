// SLUS-01324 and SLES-03552. Adapted from plaught-armor/bof4-recomp
// port/src/qol/{encounter,rewards,speed,map_geometry}.odin (see README).
#include "bof.h"
#include <stdio.h>
#include <string.h>

const Option options[] = {
    {"Display", {"4:3", "Widescreen", "Vita 960x544"}, {ORIGINAL,WIDE,VITA_FULL}, 3, VITA_FULL},
    {"Fast forward", {"Off","2x","3x","4x"}, {1,2,3,4}, 4, 1},
    {"Battle speed", {"1x","2x","3x","4x"}, {1,2,3,4}, 4, 0},
    {"Random battles", {"Off","25%","50%","75%","100%"}, {0,1,2,3,4}, 5, 4},
    {"EXP", {"1x","2x","3x","5x","10x"}, {1,2,3,5,10}, 5, 0},
    {"Zenny", {"1x","2x","3x","5x","10x"}, {1,2,3,5,10}, 5, 0},
    {"FPS counter", {"Off","On","Detailed"}, {0,1,2}, 3, 1},
    {"Output FPS", {"Original","25","30","60"}, {0,25,30,60}, 4, 3},
    {"Reduce wobble", {"Off","On"}, {0,1}, 2, 1},
    {"Anti-aliasing", {"Off","On"}, {0,1}, 2, 1},
    {"Scenes / Fou-Lu FPS", {"Original","30"}, {0,30}, 2, 1},
    {"Cutscene display", {"Original","Expanded","Zoom"},
        {CUT_ORIGINAL,CUT_EXPANDED,CUT_ZOOM}, 3, CUT_EXPANDED},
};
int selection[OPTION_COUNT];
static int carry[2];
static bool battle;
static bool world;
static bool heavy_field;
bool bof_cinematic;
bool bof_expand_scene, bof_unmasked, bof_cutscene;
int bof_zoom_y = -1;
bool bof_swirl;
bool bof_scene_30;
bool bof_fast_geometry;
unsigned bof_economy;
bool world_map(void) { return world; }
bool prefer_native_rendering(void) { return world || heavy_field || bof_fast_geometry; }
static const Border borders[] = {{0,0}, {52,0}, {80,16}};
Border border;

// The European overlays use the same entry points but reference globals
// 0x2800 earlier. The six projection checks in the executable moved by 0x2688.
static unsigned data_shift, code_shift;
bool select_disc(const char *serial) {
    bool europe = !strcmp(serial, "SLES03552");
    if (!europe && strcmp(serial, "SLUS01324")) return false;
    data_shift = europe ? 0x2800 : 0;
    code_shift = europe ? 0x2688 : 0;
    return true;
}

int setting(int id) { return options[id].values[selection[id]]; }

void defaults(void) {
    for (int i = 0; i < OPTION_COUNT; i++) selection[i] = options[i].initial;
    memset(carry, 0, sizeof carry);
}

bool load_options(const char *file) {
    FILE *f = fopen(file, "rb");
    if (!f) return false;
    int values[OPTION_COUNT];
    bool ok = true;
    for (int i = 0; i < OPTION_COUNT; i++) {
        int result = fscanf(f, "%2d", values+i);
        if (i >= SHOW_FPS && result == EOF && feof(f)) {
            values[i] = options[i].initial; // older settings
            continue;
        }
        if (result != 1 || values[i] < 0 ||
            values[i] >= options[i].count) { ok = false; break; }
    }
    fclose(f);
    if (ok) memcpy(selection, values, sizeof values);
    return ok;
}

bool save_options(const char *file) {
    FILE *f = fopen(file, "wb");
    if (!f) return false;
    for (int i = 0; i < OPTION_COUNT; i++) fprintf(f, "%d\n", selection[i]);
    bool ok = !ferror(f);
    return fclose(f) == 0 && ok;
}

static unsigned read32(const uint8_t *ptr) {
    uint32_t v;
    memcpy(&v, ptr, sizeof v);
    return v;
}

// These tags only live on the emulation thread. The game builds its
// ordering table ahead of DMA, so accept projections up to four ticks old.
// The worker receives a private copy with the extra bits in unused X bits.
static uint16_t projections[384][512];
static unsigned stamp, last_field;
bool bof_track;

void bof_project(int x, int y, unsigned fx, unsigned fy) {
    if ((unsigned)(x+96) >= 512 || (unsigned)(y+64) >= 384) return;
    projections[y+64][x+96] = (stamp<<2) | (fx >= 32768) | ((fy >= 32768)<<1);
}

bool bof_tag_polygon(uint32_t *cmd) {
    unsigned op = cmd[0] >> 24;
    if (!bof_track || (op & 0xe4) != 0x24) return false;
    unsigned count = op & 8 ? 4 : 3, stride = op & 16 ? 3 : 2;
    unsigned tags[4] = {0}, matched = 0;
    for (unsigned i=0; i<count; i++) {
        uint32_t xy = cmd[1+i*stride];
        int x = (int16_t)xy + 96, y = (int16_t)(xy>>16) + 64;
        // A tile straddling the edge can have a far corner outside the
        // projection cache. Keep that corner at integer precision, but
        // give its shared edge the same offsets as the adjacent tile.
        if ((unsigned)x >= 512 || (unsigned)y >= 384) continue;
        unsigned tag = projections[y][x];
        if (stamp - (tag>>2) > 4) return false;
        tags[i] = tag & 3;
        matched++;
    }
    if (!matched) return false;
    for (unsigned i=0; i<count; i++) {
        uint32_t *xy = cmd+1+i*stride;
        *xy = (*xy & ~0xf800u) | 0x1000u | (tags[i]<<14);
    }
    return true;
}

// A cold field load and the start of the battle overlay can each block
// the core for several audio callbacks. Give the frontend advance notice
// without changing the game's encounter roll or the number of steps.
static enum Transition transition(unsigned mode, const uint8_t *ram) {
    static unsigned previous_mode, previous_steps, recent;
    static bool first_field;
    if (mode != previous_mode) {
        first_field = mode == 1 && previous_mode == 0;
        previous_mode = mode;
        recent = previous_steps = 0;
    }
    if (first_field) return FIRST_FIELD;
    if (mode != 2 || world || !setting(ENCOUNTERS) ||
        read32(ram + ENGINE_SLOT) != 15 || (ram[FIELD_FLAGS-data_shift+1] & 0x20)) {
        recent = previous_steps = 0;
        return NO_TRANSITION;
    }
    unsigned steps = ram[STEPS_LEFT-data_shift];
    // 0xff requests a new roll. A stationary party should not keep
    // extra audio latency just because the next battle is nearby.
    if (steps > 10 || steps > previous_steps) recent = 0;
    else if (steps < previous_steps && previous_steps != 0xff) recent = 80;
    else if (recent) recent--;
    previous_steps = steps;
    return recent ? APPROACHING_BATTLE : NO_TRANSITION;
}

enum Transition follow_mode(uint8_t *ram) {
    unsigned mode = read32(ram + GAME_MODE - data_shift) & 0xffff;
    battle = mode == 5;
    // Keep the framing through dialogue, camera turns and shop visits.
    // Square changes the mode before fading the field to black. Retain
    // its full viewport until SGAMEN replaces the GAME overlay.
    bool fading = mode == 3 && read32(ram + MENU_SLOT) == 0x16;
    // The party leader runs program 17 on world maps. MAP_ID can already
    // refer to the destination while the map is still on the screen.
    unsigned leader = ram[LEADER_ID - data_shift];
    unsigned program = leader < 3 ?
        ram[FIELD_OBJ - data_shift + leader*FIELD_OBJ_SIZE + 4] : 0;
    world = (mode == 2 || fading) && program == 17;
    unsigned location = read32(ram + FIELD_MAP - data_shift);
    unsigned field = location & 0xffff, section = (location >> 16) & 255;
    // The first Cliff section exhausts the audio buffer while scrolling
    // past the bridges. Keep the expanded margins and reuse the VRAM center.
    bool field_mode = mode == 2 || mode == 4;
    // L1/R1 switches the field to mode 6 and the leader to program 3.
    // Keep the rendering path stable through the entire turn.
    bool turning = mode == 6;
    bool fou_lu = field_mode && !section && (field == TOMB || field == WATERFALL);
    heavy_field = (field_mode || turning) && !section &&
                  (field == CLIFF || field == TOMB || field == WATERFALL);
    // The camp pan and Fou-Lu's entrance stay letterboxed through field
    // mode (2) and dialogue (4). The tomb script drops flag 0x08 when
    // Fou-Lu starts walking, while 0x40 and the scripted walk remain.
    bool camp = field_mode && field == CLIFF && section >= 2 && section <= 4;
    unsigned flags = ram[FIELD_FLAGS - data_shift];
    bool scripted = (fou_lu || camp) && (flags & 0x48) == 0x48;
    if (fou_lu && field == TOMB && (flags & 0x40) && program == 2)
        scripted = true;
    // The same scripted leader and camera flags occur on different maps.
    // Require both flags on entry; keep the scripted walk through dialogue
    // until the camera releases or control returns. Never latch across maps.
    static bool camera_script;
    bool field_engine = (field_mode || turning) && read32(ram + ENGINE_SLOT) == 15;
    camera_script = field_engine && !turning && program == 2 &&
                    (flags & 0x40) && ((flags & 8) || (camera_script && last_field == field));
    // Keep the new cadence during Fou-Lu's playable fields, including
    // subsequent maps. Framing is independent of the timing option.
    bool emperor = field_engine && (turning ? program == 3 : program == 1 || program == 2) &&
                   ram[PARTY_SLOTS-data_shift] == FOU_LU;
    bof_scene_30 = (camera_script || emperor) && setting(SCENE_FPS);
    // Sarai's outdoor market can miss the second vblank just drawing
    // tiles and models. Give those blocks the scene budget independently
    // of the video clock: ordinary PAL walking still uses 50 Hz.
    bool sarai = field_engine && !world && field == SARAI && !section;
    bof_fast_geometry = bof_scene_30 || sarai;
    // The crater event uses framebuffer feedback through the dragon shot.
    // Keep that event in its original viewport.
    bool event = mode == 4 && field != CRATER;
    // Keep the last shot on screen while the next field loads (e.g. the
    // moon between Cliff and the tomb). Disc timing still applies here.
    bool hold = mode == 1 && bof_cutscene && (flags & 0x40);
    bool scene = mode == 2 || fading || event || battle || turning || mode == 7 ||
                 (hold && bof_expand_scene);
    bof_cutscene = scripted || camera_script || hold || (mode == 4 && field == CRATER);
    // Both opening sand flier maps use a finite sky backdrop. The ground
    // ends short of the horizon outside the original viewport.
    bool backdrop = field == SAND_FLIER_NIGHT || field == SAND_FLIER_DAY;
    bool expand = scene && bof_cutscene && !backdrop && setting(CUTSCENE) == CUT_EXPANDED &&
                  setting(VIEW) != ORIGINAL;
    bool track = setting(STEADY) && scene && !prefer_native_rendering();
    stamp += (track != bof_track || last_field != field) ? 5 : 1;
    if (stamp >= 16384 || stamp < 5) {
        memset(projections,0,sizeof projections);
        stamp = 5;
    }
    last_field = field;
    bof_track = track;
    Border next = borders[scene && (!bof_cutscene || expand) ? setting(VIEW) : ORIGINAL];
    if (border.x != next.x || border.y != next.y || bof_expand_scene != expand) {
#if defined(__vita__) || defined(BOF_TEST_WORKER)
        extern void bof_wait_renderer(void);
        bof_wait_renderer();
#endif
        border = next;
        bof_expand_scene = expand;
    }
    return transition(mode,ram);
}

// The game masks 20 lines at each edge, but dialogue boxes can overlap
// the inner four. Check the outer 16 lines (32 at 2x), on both edges.
// The masks fade with the scene, so compare 16-bit pixels to the first
// pixel of the top bar instead of requiring black.
bool letterboxed(const void *src, unsigned w, unsigned h, size_t pitch) {
    if (!((w == 848 && h == 480) || (w == 960 && h == 544))) return false;
    const uint8_t *center = (const uint8_t *)src + (h-480)/2*pitch + (w-640);
    if (memcmp(center, center+2, (640-1)*2)) return false;
    for (unsigned y = 0; y < 32; y++)
        if (memcmp(center + y*pitch, center, 640*2) ||
            memcmp(center + (479-y)*pitch, center, 640*2)) return false;
    return true;
}

// Zoom normally crops equally above and below. A dialogue panel overlaps
// the innermost four lines of a mask, so shift the crop to include it.
int zoom_top(const void *src, unsigned w, unsigned h, size_t pitch) {
    if (setting(CUTSCENE) != CUT_ZOOM || !bof_cutscene ||
        !((w == 320 && h == 240) || (w == 640 && h == 480))) return -1;
    const uint8_t *p = src;
    unsigned scale = w/320, crop = (w*544+480)/960;
    const uint8_t *upper = p + 18*scale*pitch;
    const uint8_t *lower = p + 221*scale*pitch;
    bool top = memcmp(upper,upper+2,(w-1)*2) != 0;
    bool bottom = memcmp(lower,lower+2,(w-1)*2) != 0;
    if (top != bottom) return top ? 16*scale : h - 16*scale - crop;
    return (h-crop)/2;
}

// LAYER_SETUP copies the camera's two tile radii to scratchpad just
// before calling one of these two routines (diamond or rectangular).
bool tile_setup(uint32_t pc) {
    pc += code_shift;
    return pc == 0x80143654u || pc == 0x801437e4u;
}

void expand_tiles(uint8_t *scratch) {
    if (!border.x || battle) return;
    uint16_t radii[2];
    memcpy(radii, scratch + 0x88, sizeof radii);
    // Both map axes contribute to screen width as the camera rotates.
    // Stay within the game's 64-row list. Leave disabled layers alone.
    for (int i = 0; i < 2; i++) {
        unsigned r = radii[i];
        if (r && r < 31) {
            r += (r * border.x + 159) / 160;
            radii[i] = r > 31 ? 31 : r;
        }
    }
    memcpy(scratch + 0x88, radii, sizeof radii);
}

int speed(bool forward) {
    int normal = battle ? setting(BATTLE) : 1;
    return forward && setting(FORWARD) > normal ? setting(FORWARD) : normal;
}

static void scale(uint8_t *ptr, int factor) {
    if (factor == 1) return;
    uint64_t value = (uint64_t)read32(ptr) * factor;
    uint32_t total = value > 9999999 ? 9999999 : (uint32_t)value;
    memcpy(ptr, &total, sizeof total);
}

// Called before the original function, including after an overlay swap.
// True means return directly to the caller with v0 already filled in.
bool game_hook(uint32_t pc, uint8_t *ram, uint32_t *regs) {
    unsigned overlay = read32(ram + ENGINE_SLOT);
    if (pc == BTLEND_INIT && overlay == 0x35 && ram[SCREEN_STATE-data_shift] == 4) {
        scale(ram + EXP_TOTAL - data_shift, setting(EXP));
        scale(ram + ZENNY_TOTAL - data_shift, setting(ZENNY));
    }
    if (pc == ENCOUNTER_CHECK && overlay == 15 && setting(ENCOUNTERS) != 4) {
        unsigned obj = regs[4] & 0x1fffffff;
        if (obj >= 0x200000 - 0x4d || ram[obj+1] != ram[LEADER_ID-data_shift] ||
            ram[0x114870-data_shift] || (ram[0x1172ab-data_shift] & 0x20)) return false;
        // Let the game roll its next budget and perform the area checks.
        // Gate whole movement calls, separately for walking and running.
        if (ram[STEPS_LEFT-data_shift] == 0xff) return false;
        unsigned walking = ram[obj+0x4d] & 1;
        int steps = carry[walking] + setting(ENCOUNTERS);
        carry[walking] = steps % 4;
        if (steps < 4) {
            regs[2] = 0;
            return true;
        }
    }
    return false;
}

// Each corner tests (u16)(coord + 16) < size + 32. Expand both
// constants together, retaining the packet budget and backface checks.
// These ranges are generated from tools/patches.tsv by Make.
uint32_t bounds_instruction(uint32_t pc, uint32_t word) {
    static const unsigned tests[] = {
        #include "bounds.inc"
    };
    pc += code_shift;
    if (pc < tests[0] || pc >= tests[5]+0xe0) return word;
    for (unsigned i = 0; i < 6; i++) {
        unsigned offset = pc - tests[i];
        if (offset >= 0xe0) continue;
        bool y = offset % 0x38 >= 0x1c;
        Border b = borders[setting(VIEW)];
        unsigned extra = y ? b.y : b.x;
        unsigned op = word >> 26, imm = word & 65535;
        if (op == 9 && imm == 16) return word + extra; // addiu
        if ((op == 10 || op == 11) && imm == (y ? 272 : 352))
            return word + extra * 2; // slti/sltiu
        break;
    }
    return word;
}

// Resident tile and model drawing routines, in US executable coordinates.
bool scene_geometry(uint32_t pc) {
    pc += code_shift;
    return bof_fast_geometry && pc >= 0x80143930u && pc < 0x80149f20u;
}
