#ifndef BOF_VITA_H
#define BOF_VITA_H
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

enum { ORIGINAL, WIDE, VITA_FULL };
enum { CUT_ORIGINAL, CUT_EXPANDED, CUT_ZOOM };
enum { VIEW, FORWARD, BATTLE, ENCOUNTERS, EXP, ZENNY, SHOW_FPS, OUTPUT_FPS,
       STEADY, ANTIALIAS, SCENE_FPS, CUTSCENE, OPTION_COUNT };
typedef struct {
    const char *name;
    const char *labels[6];
    int values[6];
    int count, initial;
} Option;
extern const Option options[OPTION_COUNT];
extern int selection[OPTION_COUNT];
void defaults(void);
bool load_options(const char *file);
bool save_options(const char *file);
int setting(int id);
int speed(bool forward);
bool select_disc(const char *serial);

// Coordinates in the game's original units. The enhanced GPU doubles both.
typedef struct { int x, y; } Border;
extern Border border;
extern bool bof_cinematic;
extern bool bof_expand_scene, bof_unmasked, bof_cutscene;
extern int bof_zoom_y;
int zoom_top(const void *src, unsigned w, unsigned h, size_t pitch);
extern bool bof_swirl;
extern unsigned bof_economy;
extern bool bof_track;
extern bool bof_scene_30;
extern bool bof_fast_geometry;
bool scene_geometry(uint32_t pc);
void bof_project(int x, int y, unsigned fx, unsigned fy);
bool bof_tag_polygon(uint32_t *cmd);
bool world_map(void);
bool prefer_native_rendering(void);
enum Transition { NO_TRANSITION, FIRST_FIELD, APPROACHING_BATTLE };
enum Transition follow_mode(uint8_t *ram);
bool letterboxed(const void *src, unsigned w, unsigned h, size_t pitch);
bool tile_setup(uint32_t pc);
void expand_tiles(uint8_t *scratch);
bool game_hook(uint32_t pc, uint8_t *ram, uint32_t *regs);
uint32_t bounds_instruction(uint32_t pc, uint32_t word);

#define ENCOUNTER_CHECK 0x801d728cu
#define BTLEND_INIT     0x801cca50u
#define GAME_MODE       0x114850
#define FIELD_MAP       0x11c944
#define SARAI           0x1000
#define CRATER          0x040d
#define SAND_FLIER_NIGHT 0x081e
#define SAND_FLIER_DAY   0x0817
#define TOMB            0x040e
#define CLIFF           0x0414
#define WATERFALL       0x0439
#define FIELD_FLAGS     0x1172aa
#define PARTY_SLOTS     0x11ad88
#define FOU_LU          6
#define LEADER_ID       0x1172af
#define FIELD_OBJ       0x116fb0
#define FIELD_OBJ_SIZE  0xfc
#define MENU_SLOT       0x1aa000
#define ENGINE_SLOT     0x1cc800
#define STEPS_LEFT      0x1172a7
#define SCREEN_STATE    0x11c99e
#define EXP_TOTAL       0x11df48
#define ZENNY_TOTAL     0x11df4c
#endif
