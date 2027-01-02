#include "bof.h"
#include "audio.h"
#include "pacing.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static uint8_t ram[0x200000];
static uint32_t regs[32];

static void check_output(void) {
    // Both spatial samples together must preserve temporal opacity to
    // within half a step for every possible 8-bit blend weight.
    for (unsigned a=0; a<=255; a++) {
        unsigned first = first_sample_alpha(a), second = a/2;
        assert(first <= 255);
        unsigned total = first*(255-second) + second*255;
        assert(total + 127 >= a*255 && total <= a*255 + 127);
    }
    for (int i=1; i<options[OUTPUT_FPS].count; i++) {
        selection[OUTPUT_FPS] = i;
        unsigned fps = setting(OUTPUT_FPS);
        uint64_t due = 0;
        for (unsigned j=0; j<fps; j++) due = next_output(due,due,fps);
        assert(due >= 999970 && due <= 1000030);
        assert(next_output(due,2000000,fps) > 2000000);
    }
    assert(mix_weight(20000,40000,25)==255);
    assert(mix_weight(20000,40000,30)==128);
    assert(mix_weight(20000,40000,60)==128);
    assert(mix_weight(40000,40000,60)==255);
    assert(mix_weight(1000,100000,60)==255);
    assert(mix_weight(1000,33334,30)==255);
}

static void check_projection(void) {
    uint32_t cmd[] = {0x3c000000, 10,0,0, 20,0,0, 30,0,0, 40,0};
    ram[GAME_MODE] = 2;
    follow_mode(ram);
    assert(bof_track && !bof_tag_polygon(cmd));
    for (unsigned i=0; i<4; i++)
        bof_project((i+1)*10,0,(i&1)*32768,(i&2)*16384);
    for (int i=0; i<4; i++) follow_mode(ram);
    uint32_t copy[12];
    memcpy(copy,cmd,sizeof cmd);
    assert(bof_tag_polygon(copy));
    for (unsigned i=0; i<4; i++)
        assert(copy[1+3*i] == (cmd[1+3*i] | 0x1000 | (i<<14)));
    memcpy(copy,cmd,sizeof cmd);
    copy[1] = (uint16_t)-140;
    assert(bof_tag_polygon(copy));
    assert(copy[1] == (0x1000 | (-140 & 0x7ff)) && copy[4] == (20 | 0x5000));
    memcpy(copy,cmd,sizeof cmd);
    copy[1] = 15; // unmatched on-screen coordinate: leave the polygon alone
    assert(!bof_tag_polygon(copy) && copy[4]==20);
    follow_mode(ram);
    assert(!bof_tag_polygon(cmd));
    selection[STEADY]=0;
    follow_mode(ram);
    assert(!bof_track);
    defaults();
}

static void check_audio(void) {
    AudioBuffer b = {0};
    int16_t input[2*CAPACITY], out[2*512];
    for (int i=0; i<2*CAPACITY; i++) input[i] = i+1;
    assert(enqueue(&b,input,1000) == 1000);
    play_audio(&b,(uint8_t *)out,512);
    assert(!out[0] && !out[1023] && b.queued == 1000 && !b.underruns);
    assert(enqueue(&b,input+2000,PRIME-1000) == PRIME-1000);
    for (int i=0; i<PRIME/512; i++) {
        play_audio(&b,(uint8_t *)out,512);
        assert(!memcmp(out,input+i*1024,sizeof out));
    }
    assert(b.playing && !b.queued);
    assert(enqueue(&b,input,100) == 100);
    play_audio(&b,(uint8_t *)out,512);
    assert(out[199]==200 && !out[200] && !b.playing && b.underruns==1);
    play_audio(&b,(uint8_t *)out,512);
    assert(b.underruns==1);
    assert(enqueue(&b,input,CAPACITY) == CAPACITY && !enqueue(&b,input,1));
    for (int i=0; i<CAPACITY/512; i++) {
        play_audio(&b,(uint8_t *)out,512);
        assert(!memcmp(out,input+i*1024,sizeof out));
    }
}

// Model the 512-frame SDL callback independently of emulated ticks.
// Check the measured cold-core delays at different callback phases.
static void check_reserve(int fps, int target, int ticks, int stall_us) {
    static int16_t input[2*882], out[2*512];
    unsigned batch = 44100 / fps;
    int period = (1000000+fps/2)/fps;
    for (unsigned phase=0; phase<512; phase+=64) {
        AudioBuffer b = {.queued=TARGET,.playing=true};
        unsigned long long clock = phase*1000000ULL;
        for (int i=0; i<=ticks; i++) {
            int elapsed = i==ticks ? stall_us :
                period + audio_correction(b.queued,target);
            if (i<ticks) assert(enqueue(&b,input,batch)==batch);
            clock += 44100ULL*elapsed;
            while (clock >= 512000000) {
                play_audio(&b,(uint8_t *)out,512);
                clock -= 512000000;
            }
        }
        assert(b.playing && !b.underruns);
    }
}

static void check_transitions(unsigned shift) {
    uint8_t *mode=ram+GAME_MODE-shift, *steps=ram+STEPS_LEFT-shift;
    ram[ENGINE_SLOT]=15;
    *mode=0;
    assert(follow_mode(ram)==NO_TRANSITION);
    *mode=1;
    assert(follow_mode(ram)==FIRST_FIELD);
    assert(follow_mode(ram)==FIRST_FIELD);
    *mode=2;
    *steps=0xff;
    assert(follow_mode(ram)==NO_TRANSITION);
    *steps=11;
    assert(follow_mode(ram)==NO_TRANSITION);
    *steps=9;
    assert(follow_mode(ram)==APPROACHING_BATTLE);
    for (int i=0; i<80; i++) follow_mode(ram);
    assert(follow_mode(ram)==NO_TRANSITION);
    *steps=8;
    assert(follow_mode(ram)==APPROACHING_BATTLE);
    ram[FIELD_FLAGS-shift+1]=0x20;
    *steps=7;
    assert(follow_mode(ram)==NO_TRANSITION);
    ram[FIELD_FLAGS-shift+1]=0;
    selection[ENCOUNTERS]=0;
    *steps=6;
    assert(follow_mode(ram)==NO_TRANSITION);
    selection[ENCOUNTERS]=4;
    *steps=0xff;
    assert(follow_mode(ram)==NO_TRANSITION);
    *steps=3;
    assert(follow_mode(ram)==NO_TRANSITION);
    *steps=1;
    assert(follow_mode(ram)==APPROACHING_BATTLE);
    *steps=0;
    assert(follow_mode(ram)==APPROACHING_BATTLE);
    *mode=5;
    assert(follow_mode(ram)==NO_TRANSITION);
    *mode=1;
    assert(follow_mode(ram)==NO_TRANSITION);
    *mode=0;
    ram[ENGINE_SLOT]=0;
}

static unsigned total(unsigned addr) {
    uint32_t word;
    memcpy(&word, ram + addr, 4);
    return word;
}

static void check_scene_fps(unsigned shift) {
    uint8_t *map = ram + FIELD_MAP - shift;
    uint8_t *mode = ram + GAME_MODE - shift;
    uint8_t *flags = ram + FIELD_FLAGS - shift;
    uint8_t *program = ram + FIELD_OBJ - shift + 4;
    uint8_t *party = ram + PARTY_SLOTS - shift;
    uint32_t site = shift ? 0x80141504 : 0x80143b84;
    ram[ENGINE_SLOT] = 15;
    *mode = 2;
    map[0] = 0x14;
    map[1] = 0x10; // a different field, outside the early map list
    *flags = 0x48;
    *program = 1;
    follow_mode(ram);
    assert(!bof_scene_30 && border.x == 80);
    *program = 2;
    unsigned backdrops[] = {SAND_FLIER_NIGHT, SAND_FLIER_DAY};
    for (unsigned i=0; i<2; i++) {
        map[0] = backdrops[i] & 255;
        map[1] = backdrops[i] >> 8;
        follow_mode(ram);
        assert(bof_scene_30 && bof_cutscene && !bof_expand_scene && !border.x);
    }
    map[0] = 0x14;
    map[1] = 0x10;
    follow_mode(ram);
    assert(bof_scene_30 && border.x == 80 && !bof_track && prefer_native_rendering());
    assert(bof_cutscene && bof_expand_scene);
    for (int i = CUT_ORIGINAL; i <= CUT_ZOOM; i++) {
        selection[CUTSCENE] = i;
        follow_mode(ram);
        assert(bof_scene_30 && bof_cutscene);
        assert(bof_expand_scene == (i == CUT_EXPANDED));
        assert(border.x == (bof_expand_scene ? 80 : 0));
    }
    selection[CUTSCENE] = CUT_EXPANDED;
    selection[VIEW] = WIDE;
    follow_mode(ram);
    assert(bof_expand_scene && border.x == 52 && !border.y);
    selection[VIEW] = ORIGINAL;
    follow_mode(ram);
    assert(!bof_expand_scene && !border.x);
    selection[VIEW] = VITA_FULL;
    assert(scene_geometry(site) && !scene_geometry(ENCOUNTER_CHECK));
    assert(bounds_instruction(site,0x24420010)==0x24420060);
    *mode = 4;
    *flags = 0x40;
    follow_mode(ram);
    assert(bof_scene_30 && border.x == 80);
    *mode = 1;
    follow_mode(ram);
    assert(!bof_scene_30 && bof_cutscene && bof_expand_scene && border.x == 80);
    *mode = 4;
    map[0]++;
    follow_mode(ram);
    assert(!bof_scene_30 && border.x == 80);
    *mode = 2;
    *flags = 0;
    *program = 1;
    *party = FOU_LU;
    selection[CUTSCENE] = CUT_ZOOM;
    follow_mode(ram);
    assert(bof_scene_30 && border.x == 80 && border.y == 16);
    assert(!bof_cutscene && !bof_expand_scene);
    *mode = 6;
    *program = 3;
    follow_mode(ram);
    assert(bof_scene_30 && scene_geometry(site) && !bof_cutscene);
    *mode = 2;
    *program = 1;
    selection[CUTSCENE] = CUT_EXPANDED;
    assert(bounds_instruction(site,0x24420010)==0x24420060);
    selection[SCENE_FPS] = 0;
    follow_mode(ram);
    assert(!bof_scene_30 && !scene_geometry(site) && bof_track);
    selection[SCENE_FPS] = 1;
    *program = 17;
    follow_mode(ram);
    assert(!bof_scene_30 && world_map());
    *program = 1;
    *mode = 5;
    follow_mode(ram);
    assert(!bof_scene_30);
    *mode = 2;
    *party = *program = ram[ENGINE_SLOT] = 0;
    memset(map,0,4);
    follow_mode(ram);
}

static void check_sarai(unsigned shift) {
    uint8_t *map = ram + FIELD_MAP - shift;
    uint8_t *mode = ram + GAME_MODE - shift;
    uint8_t *program = ram + FIELD_OBJ - shift + 4;
    uint32_t site = shift ? 0x80141504 : 0x80143b84;
    ram[ENGINE_SLOT] = 15;
    map[0] = 0;
    map[1] = 0x10;
    *program = 1;
    for (int view = ORIGINAL; view <= VITA_FULL; view++) {
        selection[VIEW] = view;
        for (int timing = 0; timing <= 1; timing++) {
            selection[SCENE_FPS] = timing;
            for (*mode = 2; *mode <= 6; *mode += 2) {
                *program = *mode == 6 ? 3 : 1;
                follow_mode(ram);
                assert(scene_geometry(site) && !scene_geometry(ENCOUNTER_CHECK));
                assert(!bof_scene_30 && !bof_cutscene && !bof_expand_scene);
                assert(prefer_native_rendering() && !bof_track);
                assert(border.x == (view == ORIGINAL ? 0 : view == WIDE ? 52 : 80));
            }
        }
    }
    for (int i = 0; i <= 7; i++) {
        if (i == 2 || i == 4 || i == 6) continue;
        *mode = i;
        follow_mode(ram);
        assert(!scene_geometry(site) && !prefer_native_rendering());
    }
    *mode = 2;
    *program = 17;
    follow_mode(ram);
    assert(world_map() && !scene_geometry(site));
    *program = 1;
    ram[ENGINE_SLOT] = 0;
    follow_mode(ram);
    assert(!scene_geometry(site) && bof_track);
    ram[ENGINE_SLOT] = 15;
    map[0] = 1;
    map[1] = 2; // tavern
    follow_mode(ram);
    assert(!scene_geometry(site) && bof_track);
    ram[ENGINE_SLOT] = *program = 0;
    memset(map,0,4);
}

static void check_scenes(unsigned shift) {
    uint8_t *map = ram + FIELD_MAP - shift;
    uint8_t *mode = ram + GAME_MODE - shift;
    uint8_t *flags = ram + FIELD_FLAGS - shift;
    selection[VIEW] = VITA_FULL;
    unsigned fields[] = {TOMB, WATERFALL};
    for (unsigned i=0; i<2; i++) {
        map[0] = fields[i] & 255;
        map[1] = fields[i] >> 8;
        *flags = 0x48;
        for (*mode=2; *mode<=4; *mode+=2) {
            follow_mode(ram);
            assert(border.x == 80 && bof_expand_scene);
            selection[CUTSCENE] = CUT_ORIGINAL;
            follow_mode(ram);
            assert(!border.x && !bof_track && prefer_native_rendering());
            selection[CUTSCENE] = CUT_EXPANDED;
        }
        *mode = 2;
        *flags = 0x40;
        ram[FIELD_OBJ-shift+4] = 2;
        follow_mode(ram);
        assert(border.x == 80 && bof_expand_scene == (fields[i] == TOMB));
        ram[FIELD_OBJ-shift+4] = 1;
        follow_mode(ram);
        assert(border.x == 80);
        *flags = 0x48;
        *mode = 5;
        follow_mode(ram);
        assert(border.x == 80 && bof_track && !prefer_native_rendering());
        *mode = 2;
        *flags = 0;
        follow_mode(ram);
        assert(border.x == 80 && !bof_track && prefer_native_rendering());
        map[2] = 1;
        follow_mode(ram);
        assert(border.x == 80 && bof_track && !prefer_native_rendering());
        map[2] = 0;
    }
    map[0] = CLIFF & 255;
    *flags = 0x48;
    follow_mode(ram);
    assert(border.x == 80 && !bof_track && prefer_native_rendering());
    *mode = 5;
    follow_mode(ram);
    assert(border.x == 80 && bof_track && !prefer_native_rendering());
    *mode = 2;
    map[2] = 2;
    follow_mode(ram);
    assert(border.x == 80 && bof_expand_scene);
    selection[CUTSCENE] = CUT_ZOOM;
    follow_mode(ram);
    assert(!border.x);
    selection[CUTSCENE] = CUT_EXPANDED;
    *flags = 0;
    follow_mode(ram);
    assert(border.x == 80 && bof_track);
    map[0] = CRATER & 255;
    map[1] = CRATER >> 8;
    map[2] = 0;
    *mode = 4;
    *flags = 0x48;
    follow_mode(ram);
    assert(bof_cutscene && !bof_expand_scene && !border.x);
    *mode = 2;
    *flags = 0;
    follow_mode(ram);
    assert(!bof_cutscene && !bof_expand_scene && border.x == 80);
    memset(map,0,4);
}

static void check_zoom(void) {
    static uint16_t src[480][1024];
    selection[CUTSCENE] = CUT_ZOOM;
    assert(!bof_cutscene && zoom_top(src,320,240,sizeof src[0]) == -1);
    bof_cutscene = true;
    for (int s=1; s<=2; s++) {
        int w = 320*s, h = 240*s, crop = s == 1 ? 181 : 363;
        size_t pitch = sizeof src[0];
        assert(zoom_top(src,w,h,pitch) == (h-crop)/2);
        src[18*s][50] = 1;
        assert(zoom_top(src,w,h,pitch) == 16*s);
        src[18*s][50] = 0;
        src[221*s][50] = 1;
        assert(zoom_top(src,w,h,pitch) + crop == 224*s);
        src[221*s][50] = 0;
    }
    assert(zoom_top(src,320,224,sizeof src[0]) == -1);
    selection[CUTSCENE] = CUT_EXPANDED;
    assert(zoom_top(src,320,240,sizeof src[0]) == -1);
    bof_cutscene = false;
}

int main(void) {
    check_audio();
    for (int fps=50; fps<=60; fps+=10) {
        check_reserve(fps,BATTLE_TARGET,80,157000);
        check_reserve(fps,LOAD_TARGET,200,400000);
    }
    assert(audio_correction(TARGET,TARGET)==0);
    assert(audio_correction(BATTLE_TARGET,TARGET)==1500);
    assert(!select_disc("SLES00000"));
    assert(select_disc("SLUS01324"));
    defaults();
    check_transitions(0);
    check_scene_fps(0);
    check_sarai(0);
    check_scenes(0);
    check_zoom();
    check_output();
    check_projection();
    assert(setting(VIEW) == VITA_FULL && speed(1) == 2 && speed(0) == 1);
    assert(setting(OUTPUT_FPS)==60 && setting(ANTIALIAS) && setting(STEADY));
    selection[VIEW] = WIDE;
    selection[BATTLE] = 2;
    ram[GAME_MODE] = 5;
    follow_mode(ram);
    assert(speed(0) == 3 && speed(1) == 3);
    selection[FORWARD] = 3;
    assert(speed(1) == 4);
    ram[GAME_MODE] = 2;
    ram[FIELD_OBJ+4] = 17;
    follow_mode(ram);
    assert(world_map());
    assert(speed(0) == 1 && border.x == 52 && !border.y);
    selection[VIEW] = VITA_FULL;
    ram[GAME_MODE] = 3;
    ram[MENU_SLOT] = 0x16;
    follow_mode(ram);
    assert(world_map());
    assert(border.x == 80 && border.y == 16);
    ram[MENU_SLOT] = 0x11;
    follow_mode(ram);
    assert(!world_map());
    assert(!border.x && !border.y);
    for (int mode = 4; mode <= 7; mode++) {
        ram[GAME_MODE] = mode;
        follow_mode(ram);
        assert(border.x == 80 && border.y == 16);
        assert(speed(false) == (mode == 5 ? 3 : 1));
    }
    ram[GAME_MODE] = 0;
    follow_mode(ram);
    assert(!border.x && !border.y);

    ram[EXP_TOTAL] = 100;
    ram[ZENNY_TOTAL] = 35;
    selection[EXP] = 4;
    selection[ZENNY] = 2;
    ram[SCREEN_STATE] = 4;
    assert(!game_hook(BTLEND_INIT, ram, regs) && total(EXP_TOTAL) == 100);
    ram[ENGINE_SLOT] = 0x35;
    ram[SCREEN_STATE] = 3;
    assert(!game_hook(BTLEND_INIT, ram, regs) && total(EXP_TOTAL) == 100);
    ram[SCREEN_STATE] = 4;
    assert(!game_hook(BTLEND_INIT, ram, regs));
    assert(total(EXP_TOTAL) == 1000 && total(ZENNY_TOTAL) == 105);
    memset(ram + EXP_TOTAL, 255, 4);
    game_hook(BTLEND_INIT, ram, regs);
    assert(total(EXP_TOTAL) == 9999999);

    regs[4] = 0x80010000;
    selection[ENCOUNTERS] = 0;
    assert(!game_hook(ENCOUNTER_CHECK, ram, regs));
    ram[ENGINE_SLOT] = 15;
    ram[STEPS_LEFT] = 255;
    assert(!game_hook(ENCOUNTER_CHECK, ram, regs));
    ram[STEPS_LEFT] = 50;
    regs[2] = 1;
    assert(game_hook(ENCOUNTER_CHECK, ram, regs) && !regs[2]);
    ram[0x10001] = 1;
    assert(!game_hook(ENCOUNTER_CHECK, ram, regs));
    ram[0x10001] = 0;
    for (int i = 0; i <= 4; i++) {
        int checks[2] = {0,0};
        selection[ENCOUNTERS] = i;
        for (int j = 0; j < 80; j++) {
            ram[0x1004d] = j%2;
            checks[j%2] += !game_hook(ENCOUNTER_CHECK, ram, regs);
        }
        assert(checks[0] == 10*i && checks[1] == 10*i);
    }

    const uint32_t sites[] = {
        #include "bounds.inc"
    };
    for (int i = 0; i < 6; i++)
        for (int corner = 0; corner < 4; corner++) {
            uint32_t pc = sites[i]+corner*0x38;
            assert(bounds_instruction(pc+4,0x24420010) == 0x24420060);
            assert(bounds_instruction(pc+12,0x2c420160) == 0x2c420200);
            assert(bounds_instruction(pc+32,0x24420010) == 0x24420020);
            assert(bounds_instruction(pc+40,0x2c420110) == 0x2c420130);
            assert(bounds_instruction(pc+4,0x8c420010) == 0x8c420010);
        }
    assert(bounds_instruction(0x80143c64,0x24420010) == 0x24420010);
    assert(select_disc("SLES03552"));
    check_transitions(0x2800);
    check_scene_fps(0x2800);
    check_sarai(0x2800);
    check_scenes(0x2800);
    ram[0x112050] = 2;
    follow_mode(ram);
    assert(!world_map());
    ram[0x114aaf] = 1;
    ram[0x1147b0 + 0xfc + 4] = 17;
    follow_mode(ram);
    assert(world_map());
    ram[0x114aaf] = 0;
    follow_mode(ram);
    assert(!world_map());
    ram[0x11a144] = 0x0d;
    ram[0x11a145] = 4;
    ram[0x112050] = 4;
    follow_mode(ram);
    assert(!border.x && !border.y);
    ram[0x112050] = 2;
    follow_mode(ram);
    assert(border.x == 80 && border.y == 16);
    static uint16_t frame[544][1024];
    frame[72][160] = frame[471][799] = frame[32][159] = 1;
    assert(letterboxed(frame,960,544,sizeof frame[0]));
    frame[472][799] = 1;
    memset(&frame[472][288], 255, 480*sizeof(uint16_t));
    frame[479][767] = 1;
    assert(letterboxed(frame,960,544,sizeof frame[0]));
    frame[480][799] = 1;
    assert(!letterboxed(frame,960,544,sizeof frame[0]));
    memset(frame,0,sizeof frame);
    assert(letterboxed(frame,848,480,sizeof frame[0]));
    frame[32][104] = 1;
    frame[447][743] = 1;
    assert(letterboxed(frame,848,480,sizeof frame[0]));
    frame[31][104] = 1;
    assert(!letterboxed(frame,848,480,sizeof frame[0]));
    assert(!letterboxed(frame,640,480,sizeof frame[0]));
    memset(frame, 0x55, sizeof frame);
    frame[240][450] = 0xf000;
    assert(letterboxed(frame,960,544,sizeof frame[0]));
    frame[32][161]++;
    assert(!letterboxed(frame,960,544,sizeof frame[0]));
    assert(tile_setup(0x80140fcc) && tile_setup(0x8014115c));
    assert(!tile_setup(0x80143654));
    uint8_t scratch[1024] = {[0x88]=10,[0x8a]=8};
    expand_tiles(scratch);
    assert(scratch[0x88] == 15 && scratch[0x8a] == 12);
    selection[VIEW] = WIDE;
    follow_mode(ram);
    expand_tiles(scratch);
    assert(scratch[0x88] == 20 && scratch[0x8a] == 16);
    selection[VIEW] = ORIGINAL;
    follow_mode(ram);
    expand_tiles(scratch);
    assert(scratch[0x88] == 20 && scratch[0x8a] == 16);
    selection[VIEW] = VITA_FULL;
    ram[0x112050] = 5;
    follow_mode(ram);
    expand_tiles(scratch);
    assert(scratch[0x88] == 20 && scratch[0x8a] == 16);
    assert(speed(false) == 3);
    ram[ENGINE_SLOT] = 0x35;
    ram[0x11a19e] = 4;
    ram[0x11b748] = 45;
    ram[0x11b74c] = 23;
    assert(!game_hook(BTLEND_INIT, ram, regs));
    assert(total(0x11b748) == 450 && total(0x11b74c) == 69);
    ram[ENGINE_SLOT] = 15;
    selection[ENCOUNTERS] = 0;
    ram[0x114aa7] = 255;
    assert(!game_hook(ENCOUNTER_CHECK, ram, regs));
    ram[0x114aa7] = 10;
    assert(game_hook(ENCOUNTER_CHECK, ram, regs));
    assert(bounds_instruction(0x80141504,0x24420010) == 0x24420060);
    assert(bounds_instruction(0x80141528,0x2c420110) == 0x2c420130);
    assert(bounds_instruction(0x80143b8c,0x24420010) == 0x24420010);
    assert(select_disc("SLUS01324"));
    assert(tile_setup(0x80143654) && tile_setup(0x801437e4));
    assert(bounds_instruction(0x80141504,0x24420010) == 0x24420010);
    selection[SHOW_FPS] = 2;
    selection[OUTPUT_FPS] = 2;
    selection[STEADY] = 0;
    selection[ANTIALIAS] = 0;
    selection[SCENE_FPS] = 0;
    selection[CUTSCENE] = CUT_ZOOM;
    assert(save_options("build/test.cfg"));
    defaults();
    assert(load_options("build/test.cfg") && setting(VIEW) == VITA_FULL);
    assert(setting(SHOW_FPS)==2);
    assert(setting(OUTPUT_FPS)==30 && !setting(STEADY) && !setting(ANTIALIAS));
    assert(!setting(SCENE_FPS) && setting(CUTSCENE)==CUT_ZOOM);
    FILE *f = fopen("build/test.cfg","wb");
    assert(f);
    fputs("1\n1\n0\n4\n0\n0\n2\n0\n0\n",f); // Older settings: explicit Original and wobble off
    fclose(f);
    assert(load_options("build/test.cfg") && setting(ANTIALIAS));
    assert(setting(SCENE_FPS)==30 && setting(CUTSCENE)==CUT_EXPANDED);
    assert(setting(VIEW)==WIDE && !setting(OUTPUT_FPS) && !setting(STEADY));
    f = fopen("build/test.cfg","wb");
    assert(f);
    fputs("2\n3\n3\n4\n0\n0\n",f);
    fclose(f);
    assert(load_options("build/test.cfg") && setting(SHOW_FPS)==1);
    assert(setting(OUTPUT_FPS)==60 && setting(STEADY) && setting(ANTIALIAS));
    assert(setting(VIEW)==VITA_FULL && speed(true)==4);
    f = fopen("build/test.cfg","wb");
    assert(f);
    fputs("0\n99\n",f);
    fclose(f);
    assert(!load_options("build/test.cfg") && setting(VIEW) == VITA_FULL);
    remove("build/test.cfg");
    puts("Game hooks, bounds, speed and settings passed");
}
