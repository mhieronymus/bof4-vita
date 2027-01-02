# Building and testing

The Vita frontend is written in C. A normal build needs no disc dump,
BIOS, desktop port checkout, or Odin toolchain.

## Build the VPK

Use Linux with Git, GNU Make, awk, sed, and the standard hard-float
[VitaSDK](https://vitasdk.org/). Install the SDK's `sdl2` package
(tested with SDL 2.32.8). From the root of this repository:

```sh
export VITASDK=/usr/local/vitasdk  # change if installed elsewhere
make -j4
```

The first build fetches [PCSX-ReARMed at `e18c574`](https://github.com/libretro/pcsx_rearmed/tree/e18c57469424764a191275868fa292da5899cb42)
and its `libpicofe` submodule, applies `pcsx.patch`, and builds the
runtime. The output is `bof4.vpk`. See the [installation instructions](README.md#installation).

`build/` is disposable. The patch step restores tracked files in
`build/pcsx/`, so keep changes to the core in `pcsx.patch`. `make clean`
removes the entire build directory and VPK. **Keep personal disc dumps,
memory cards, and backups outside `build/`.**

## Tests

| Command | Requirements | Coverage |
| --- | --- | --- |
| `make test` | Host C compiler | Options migration, Sarai and Fou-Lu camera turns, scene detection, dialogue-aware zoom, blend weights, projection tracking, audio buffering, region-specific gameplay hooks, and camera bounds |
| `make test-gpu` | x86-64 Linux, SSSE3, host C compiler, Git | Both framebuffer pages, three views, half-pixel edges, cinematic masks, beam and flash, fades, night tints, battle transition, and VRAM feedback |
| `make test-arm` | VitaSDK, Zig 0.14.1, `qemu-arm` | NEON rendering, ARM recompiler calls, code invalidation, and initialization with reused memory |

`test-gpu` fetches the pinned source on its first run. `test-arm` links
the Vita core into a Linux ARM test executable with stand-ins for Vita
thread, memory, cache, and file services. Use `ZIG=/path/to/zig` and
`QEMU=/path/to/qemu-arm` to override the commands. Keep assertions enabled.

For an optional 1,800-tick startup test using your own European disc:

```sh
make test-arm-disc CUE="/absolute/path/to/Breath of Fire IV.cue"
```

This selects New Game, checks the first sand flier scene uses the original
framing with the GPU worker active, then switches scene timing repeatedly
and checks the audio sample count. Test cards go to `build/arm-save/`.
The ARM harness does not exercise SDL presentation or measure Vita speed.

For hardware testing, back up your saves first. Check camera turns, a
field exit, the world map, a battle and its reward totals, and a save/load
cycle. Try changing output FPS during play and watch whether the detailed
audio gap counter keeps increasing after normal speed resumes.

For the early European scenes, check these points with Detailed FPS on:

- In Sarai's outdoor market, walk past the stalls, rotate the camera
  through the available angles, enter the shop and return outside. Check
  `GAME`, speed and `GAPS` separately. Normal PAL movement targets
  `25 GAME 60 OUT 100%` with default settings. A drop in `GAME` at 100%
  speed indicates fewer game pictures per emulated second. Falling speed
  or a growing gap count indicates trouble keeping up on the device.
  Repeat in 4:3 and Widescreen. Check the compass, both edges of the
  viewport, and dialogue when the camera stops.
  For a repeatable camera test on a local ARM replay, start outdoors
  on map `1000`, section 0, tile (26,32), yaw `0200`, after the arrival
  conversation. Hold R1 for eight ticks out of every 50 for 800 PAL ticks.
  Count non-null video callbacks and the intervals between them. The
  target is 400 pictures at two ticks each and 705,600 stereo sample
  frames. In Vita view the scanout should stay at 480 × 272 throughout
  mode 6 (camera turn) and mode 2 (walking).
- Start the app fresh, load a Cliff save and walk near the bridges in
  the first section at 1× speed. Compare `GAPS` after loading, while
  scrolling, during the spiral and at the battle menu. It should
  stay at zero. The audio queue should return to about 100 ms by the
  command menu. Both the blue spiral and the green initiative variant
  should cover the full game image. The selected view should return
  with the battle UI centered.
- Set Display to Vita and **Cutscene display** to **Expanded**. Start a new
  game and check that the night and day sand flier shots keep their 4:3
  framing, with no gaps on the horizon. Load a Cliff save and watch the
  camera move from camp to the moon and the tomb. Look for side strips,
  horizontal masks, a stray compass at the top or a change in framing
  while the moon stays on screen. The flash should cover all four corners,
  and the light beam should reach the top. Check upper and lower dialogue.
  Repeat with Original (4:3 with masks) and Zoom (full screen, cropped).
  Check that all three return to the selected view when control resumes.
- With **Scenes / Fou-Lu FPS** set to **30**, check `GAME`, `OUT`, speed
  and `GAPS` during the tomb pan, flash, dialogue and return to control.
  Walk back and forth for at least 20 seconds in the expanded view. The
  target is 30 source pictures per second during both the pan and movement.
  Repeat with Original: on PAL, dense geometry can take three of the
  50 video ticks per second for each picture (about 17 FPS).

## Source map

- `main.c` runs the Vita frontend, controls, options screen, and SDL2
  presentation. The same core thread owns the Vita VM allocation and ARM
  recompiler across all speed and output settings.
- `bof.c` and `bof.h` implement region-specific hooks, projection tracking,
  viewport selection, and settings. `tools/patches.tsv` comes from
  [bof4-recomp](https://github.com/plaught-armor/bof4-recomp/blob/8906ac0181269f2f9845b8f4d2cd9e44de643fc4/tools/patches.tsv).
  Make extracts six camera check addresses into `build/bounds.inc`.
- `pcsx.patch` changes CPU dispatch, GTE projection, GPU command handling,
  the 2× NEON renderer, and display synchronization. It keeps the original
  PlayStation framebuffer available to effects that sample earlier draws.
- `audio.h` handles 44.1 kHz stereo buffering. `pacing.h` calculates output
  deadlines and blending weights. Presentation can use two completed
  pictures while the core writes a third.
- `sce_sys/` contains the icon, splash, and LiveArea assets.
