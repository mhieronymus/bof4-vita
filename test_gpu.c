// Exercise the actual patched command parser and display path with
// synthetic primitives. The host SIMD implementation replaces ARM assembly.
#include "plugins/gpu_neon/psx_gpu_if.c"
#include "plugins/gpulib/vout_pl.c"
#ifdef NDEBUG
#error Tests require assertions
#endif

struct psx_gpu gpu;
const unsigned char cmd_lengths[256] = {
    [2]=2, [0x20]=3, [0x25]=6, [0x28]=4, [0x2a]=4, [0x2e]=8,
    [0x32]=5, [0x3a]=7, [0x3e]=11, [0x60]=2, [0x62]=2, [0x65]=3
};
void SysPrintf(const char *fmt, ...) { (void)fmt; }
static unsigned short *pixels;
static int out_w, out_h;
static bool movie;

static void mode(int w, int h, int rw, int rh, int bpp) {
    assert(rw == 320 && rh == 240 && bpp == (movie ? 24 : 16));
    out_w = w;
    out_h = h;
}

static void flip(const void *src, int offset, int rgb24, int x, int y, int w, int h, int change) {
    (void)change;
    assert(!!rgb24 == movie && !x && !y && w == out_w && h == out_h);
    pixels = (unsigned short *)src + offset/2;
}

static void submit(uint32_t *cmds, int n) {
    uint32_t regs[16] = {0};
    int total = 0, last = 0, cmd = 0;
    int used = renderer_do_cmd_list(cmds, n, regs, &total, &last, &cmd);
    assert(used == n);
    renderer_flush_queues();
}

#define XY(x,y) ((uint16_t)(x) | ((uint32_t)(uint16_t)(y)<<16))
#define PIXEL(px,py) pixels[2*((px)+border.x) + 2048*((py)+border.y)]
static void check_cutscene(int base) {
    uint32_t field[] = {
        0x020000ff, XY(0,base), XY(320,240),
        0x2800ff00, XY(40,6), XY(120,6), XY(40,234), XY(120,234),
    };
    uint32_t masks[] = {
        0x60000000, XY(0,0), XY(320,20),
        0x60000000, XY(0,220), XY(320,20),
        0x60ff0000, XY(48,216), XY(64,8)
    };
    bof_expand_scene = !!border.x;
    submit(field,8);
    submit(masks,3);
    assert(vout_update(&gpu,0,base) && !bof_unmasked);
    // On the next page, send the pair in separate DMA packets before flip.
    submit(field,8);
    submit(masks,3);
    submit(masks+3,6);
    assert(vout_update(&gpu,0,base) && bof_unmasked == !!border.x);
    bool small = border.y && bof_economy;
    assert(!small || (out_w == 480 && out_h == 272));
    // Both mask strips are still black on the actual framebuffer.
    for (int y=0; y<240; y++) {
        int masked = y < 20 || y >= 220;
        int text = y >= 216 && y < 224;
        uint16_t color = y >= 6 && y < 234 ? 0x03e0 : 31;
        uint16_t native = text ? 0x7c00 : masked ? 0 : color;
        assert(gpu.vram[(base+y)*1024+80] == native);
        uint16_t visible = small ? pixels[(y+16)*1024+160] : PIXEL(80,y);
        assert(visible == (border.x && !text ? color : native));
    }
    submit(field,8);
    assert(vout_update(&gpu,0,base) && !bof_unmasked);
    bof_expand_scene = false;
    submit(masks,9);
    assert(vout_update(&gpu,0,base) && !bof_unmasked);
    assert(!PIXEL(80,10) && !PIXEL(80,230));
}

static void check_flash(int base) {
    // Compare the clipped radial gradient and saturated flash with the
    // generic triangle path, including the native page's mask bits.
    uint32_t flash[] = {
        0x02e85008, XY(0,base), XY(320,240), 0xe1000020,
        0x32002020, XY(184,80), 0, XY(-60,-32), 0, XY(-60,290),
        0x32002020, XY(184,80), 0, XY(420,290), 0, XY(420,-32),
        0x32002020, XY(184,80), 0, XY(420,-32), 0, XY(-60,-32),
        0x32002020, XY(184,80), 0, XY(-60,290), 0, XY(420,290),
        0x2a385878, XY(0,0), XY(320,0), XY(0,240), XY(320,240)
    };
    static uint16_t ref[272][480];
    for (int mask=0; mask<=1; mask++) {
        uint32_t set = 0xe6000000 | mask;
        submit(&set,1);
        for (int fast=0; fast<=1; fast++) {
            bof_expand_scene = fast;
            submit(flash,sizeof flash/4);
            assert(vout_update(&gpu,0,base));
            for (int y=0; y<272; y++)
                for (int x=0; x<480; x++) {
                    uint16_t val = pixels[2048*y+2*x];
                    if (fast) assert(val == ref[y][x]);
                    else ref[y][x] = val;
                }
        }
    }
    uint32_t reset = 0xe6000000;
    submit(&reset,1);
    // Both alternating texture coordinates must reach the top. Leave
    // unrelated quads alone, even at the same screen coordinates.
    for (int y=0; y<=128; y++)
        for (int x=576; x<672; x++) gpu.vram[y*1024+x] = 0x7fff;
    for (unsigned u=8; u<=40; u+=16) {
        uint32_t beam[] = {
            0x02000000, XY(0,base), XY(320,240),
            0x3e808080, XY(150,90), 0x8000+u,
            0x00808080, XY(170,90), 0x01298030+u,
            0x00787878, XY(150,13), u,
            0x00787878, XY(170,13), u+48,
            0x60000000, XY(0,0), XY(320,20),
            0x60000000, XY(0,220), XY(320,20)
        };
        submit(beam,sizeof beam/4);
        assert(vout_update(&gpu,0,base) && bof_unmasked);
        assert(!gpu.vram[base*1024+160]);
        assert(!!pixels[240] == (u != 24));
        assert(pixels[60*1024+240]);
    }
    // A movie may replace a masked scene on the same display page.
    movie = true;
    gpu.status |= PSX_GPU_STATUS_RGB24;
    assert(vout_update(&gpu,0,base) && !bof_unmasked);
    assert(out_w == 320 && out_h == 240 && pixels == gpu.vram + base*1024);
    movie = false;
    gpu.status &= ~PSX_GPU_STATUS_RGB24;
    assert(vout_update(&gpu,0,base) && bof_unmasked);
    bof_expand_scene = false;
}

static void check_effects(int base) {
    // Cliff: a moving additive layer and a fixed subtractive night tint.
    uint32_t night[] = {
        0x02808080, XY(0,base), XY(320,240), 0xe1000020,
        0x2a305050, XY(0,40), XY(320,40), XY(0,280), XY(320,280),
        0xe1000040,
        0x2a305050, XY(0,0), XY(320,0), XY(0,240), XY(320,240)
    };
    submit(night,sizeof night/4);
    assert(vout_update(&gpu,0,base));
    assert(PIXEL(160,0) != PIXEL(160,40));
    for (int j=0; j<out_h; j++) {
        int y = j/2 - border.y;
        int row = y < 0 ? 0 : y > 239 ? 239 : y;
        uint16_t expected = gpu.vram[(base+row)*1024+160];
        for (int i=0; i<out_w; i++)
            assert(pixels[j*1024+i] == expected);
    }
    // Smaller UI panels should still end at the original bounds.
    uint32_t panel[] = {0x2affffff, XY(0,0), XY(320,0), XY(0,80), XY(320,80)};
    submit(panel,5);
    assert(vout_update(&gpu,0,base));
    assert(!PIXEL(50,50) && PIXEL(50,81));
    if (border.x) assert(PIXEL(-1,50) && PIXEL(320,50));

    // Split the two feedback quads across lists as happens during DMA.
    uint32_t page = base ? 0 : 0x100000;
    uint32_t spin[] = {
        0x2e802020, XY(0,-1), 0x7fc00000, XY(128,-1), page|0x01000080,
        XY(-1,239), 0xef00, XY(127,239), 0xef80,
        0x2e802020, XY(128,-1), 0x7fc00000, XY(320,0), page|0x010200bf,
        XY(127,239), 0xef00, XY(319,240), 0xefbf
    };
    submit(spin,9);
    assert(vout_update(&gpu,0,base) && !bof_swirl);
    submit(spin+9,9);
    assert(vout_update(&gpu,0,base) && bof_swirl == !!border.x);
    if (bof_swirl) {
        for (int y=0; y<240; y++)
            for (int x=0; x<320; x++)
                assert(PIXEL(x,y) == gpu.vram[(base+y)*1024+x]);
        assert(vout_update(&gpu,0,256-base) && !bof_swirl);
        assert(vout_update(&gpu,0,base) && bof_swirl);
    }
    submit(night,3);
    assert(vout_update(&gpu,0,base) && !bof_swirl);
    // Initiative changes the tint. The crop still requires the exact
    // framebuffer coordinates and a translucent textured quad.
    spin[0] = spin[9] = 0x2e208020;
    spin[17]--;
    submit(spin,18);
    assert(vout_update(&gpu,0,base) && !bof_swirl);
    spin[17]++;
    submit(spin,18);
    assert(vout_update(&gpu,0,base) && bof_swirl == !!border.x);
    submit(night,3);
    assert(vout_update(&gpu,0,base) && !bof_swirl);
}

static void exercise(int view, int base) {
    uint8_t *ram = calloc(1,0x200000);
    ram[GAME_MODE] = 2;
    selection[VIEW] = view;
    follow_mode(ram);
    free(ram);
    gpu.screen.src_y = base;
    renderer_notify_screen_change(&gpu.screen);
    uint32_t cmds[] = {
        0xe3000000 | (base<<10), 0xe4000000 | ((base+239)<<10) | 319,
        0xe5000000 | (base<<11),
        0x02000000, XY(0,base), XY(320,240),
        0x280000ff, XY(-40,50), XY(-20,50), XY(-40,80), XY(-20,80),
        0x2000ff00, XY(335,100), XY(355,100), XY(335,120),
        0x60ff0000, XY(20,-12), XY(10,8),
        0x280000ff, XY(120,-16), XY(130,-16), XY(120,256), XY(130,256),
        0x6000ff00, XY(160,120), XY(8,8)
    };
    submit(cmds, sizeof cmds/4);
    assert(vout_update(&gpu, 0, base));
    const int widths[] = {640,848,960};
    assert(out_w == widths[view] && out_h == (view == 2 ? 544 : 480));
    assert(PIXEL(162,122) == 0x03e0 && PIXEL(125,170) == 31);
    if (view) assert(PIXEL(-30,60) == 31 && PIXEL(338,105) == 0x03e0);
    if (view == 2) {
        assert(PIXEL(24,-9) == 0x7c00 && PIXEL(125,250) == 31);
        assert(PIXEL(125,-12) == 31);
        // A regular town page must keep all 240 native lines, including
        // the rows that an expanded cutscene replaces with scenery.
        uint16_t *full = pixels;
        bof_fast_geometry = true;
        assert(vout_update(&gpu,0,base) && !bof_unmasked && !bof_swirl);
        if (bof_economy) {
            assert(out_w == 480 && out_h == 272);
            for (int j=0; j<272; j++)
                for (int i=0; i<480; i++)
                    assert(pixels[j*1024+i] == full[j*2048+2*i]);
        } else assert(out_w == 960 && out_h == 544);
        bof_fast_geometry = false;
        assert(vout_update(&gpu,0,base) && out_w == 960 && out_h == 544);
    }
    // Two adjacent subtractive outer-ring quads from the map's top right.
    uint32_t mask[] = {
        0x02ffffff, XY(0,base), XY(320,240), 0xe1000040,
        0x3affffff, XY(329,35), 0xffffff, XY(359,53),
        0xffffff, XY(357,-8), 0xffffff, XY(392,19),
        0x3affffff, XY(293,20), 0xffffff, XY(329,35),
        0xffffff, XY(315,-30), 0xffffff, XY(357,-8)
    };
    submit(mask,sizeof mask/4);
    assert(vout_update(&gpu,0,base));
    assert(PIXEL(160,120)==0x7fff);
    if (view) assert(!PIXEL(319+border.x,-border.y));
    // Field exits have a circular mask with its outer edge first.
    uint32_t iris[] = {
        0x02ffffff, XY(0,base), XY(320,240),
        0x28000000, XY(355,39), XY(336,3), XY(252,82), XY(243,65),
        0x28000000, XY(336,3), XY(309,-29), XY(243,65), XY(230,50)
    };
    submit(iris,sizeof iris/4);
    assert(vout_update(&gpu,0,base));
    assert(PIXEL(160,120)==0x7fff);
    if (view) assert(!PIXEL(319+border.x,-border.y));
    uint32_t fade[] = {0x62ffffff, XY(0,0), XY(320,240)};
    submit(fade,3);
    assert(vout_update(&gpu,0,base));
    for (int j = 0; j < out_h; j++)
        for (int i = 0; i < out_w; i++)
            assert(!pixels[j*1024+i]);
    submit(mask,4);
    uint32_t clear[] = {0x02000000, XY(0,base), XY(320,240)};
    submit(clear,3);
    assert(vout_update(&gpu,0,base));
    for (int j = 0; j < out_h; j++)
        for (int i = 0; i < out_w; i++)
            assert(!pixels[j*1024+i]);

    // Sample a rendered polygon back as a 16-bit texture. Skipping the
    // original VRAM pass makes this return the background instead.
    uint32_t feedback[] = {
        0x280000ff, XY(40,40), XY(56,40), XY(40,56), XY(56,56),
        0xe1000100 | (base == 256 ? 16 : 0),
        0x65808080, XY(96,96), 40 | (40 << 8), XY(16,16)
    };
    submit(feedback,sizeof feedback/4);
    assert(vout_update(&gpu,0,base));
    assert(gpu.vram[(base+44)*1024+44]==31);
    assert(PIXEL(100,100)==31);
    // A half-pixel translation moves the left edge by one enhanced
    // pixel. The VRAM copy and adaptive center retain the integer edge.
    uint32_t tri[] = {
        0x25808080, XY(150,90), XY(44,0) | (44<<8),
        XY(166,90), ((0x100 | (base ? 16 : 0))<<16) | 0x2c2c,
        XY(150,106), 0x2c2c
    };
    bof_project(150,90,32768,0);
    bof_project(166,90,32768,0);
    bof_project(150,106,32768,0);
    assert(bof_tag_polygon(tri));
    submit(tri,7);
    assert(vout_update(&gpu,0,base));
    assert(gpu.vram[(base+92)*1024+150]==31);
    assert(PIXEL(150,92)==(bof_economy ? 31 : 0));
    assert(*(&PIXEL(150,92)+1)==31);
    check_effects(base);
    if (border.y && bof_economy) check_flash(base);
    check_cutscene(base);
    if (bof_economy && !border.x) {
        bof_fast_geometry = true;
        assert(vout_update(&gpu,0,base));
        assert(out_w == 320 && out_h == 240 && pixels == gpu.vram + base*1024);
        bof_fast_geometry = false;
        assert(vout_update(&gpu,0,base));
        assert(out_w == 640 && out_h == 480);
    }
}

int main(void) {
    defaults();
    gpu.vram = calloc(1024*512,2);
    renderer_init();
    egpu.enhancement_buf_ptr = (u16 *)calloc(1,ENHANCEMENT_BUF_SIZE) + 64*1024;
    gpu.get_enhancement_bufer = get_enhancement_bufer;
    gpu.screen.w = gpu.screen.hres = 320;
    gpu.screen.h = gpu.screen.vres = 240;
    gpu.state.enhancement_enable = 3;
    gpu.state.enhancement_active = gpu.state.enhancement_was_active = 1;
    egpu.enhancement_shift_x = egpu.enhancement_shift_y = 1;
    struct rearmed_cbs callbacks = {.pl_vout_set_mode=mode, .pl_vout_flip=flip};
    vout_set_config(&callbacks);
    for (int i = 0; i < 3; i++) {
        exercise(i,0);
        exercise(i,256);
        bof_economy = 1;
        exercise(i,0);
        exercise(i,256);
        bof_economy = 0;
    }
    free(egpu.enhancement_buf_ptr - 64*1024);
    free(gpu.vram);
    puts("GPU: all views, both pages, adaptive rendering, masks, night tints, battle spin and VRAM feedback passed");
}
