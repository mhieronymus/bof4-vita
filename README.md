# Breath of Fire IV for PS Vita

![Gold dragon above the desert at sunset](sce_sys/pic0.png)

**v0.9 · Experimental** · [Install](#installation) · [Controls](#controls) · [Build the VPK](BUILDING.md)

Play *Breath of Fire IV* directly from the Vita home screen using your
own European or US PlayStation disc dump. **The project will stay at 0.9
until a full playthrough has been tested.** The European game normally
draws 25 frames per second at full speed. The port targets 30 game FPS
in scripted field scenes and while playing as Fou-Lu. You can also select
30 or 60 FPS output with frame blending.

## Highlights

- **Fill the Vita screen.** See more scenery at 960 × 544, or switch to
  widescreen or the original 4:3 view. Movies keep their original framing.
- **Set your own pace.** Hold the right stick to the right for fast forward.
  Choose a separate battle speed up to 4×.
- **Choose how often to fight.** Reduce random encounters or turn them off.
  Adjust EXP and Zenny separately, up to 10× each.
- **Tune the picture.** Reduce polygon wobble, smooth edges or keep sharp
  pixels. Turn on the FPS counter to check game speed.

Push the **right stick up** or press **Start + Select** to open Vita options.

**You need a homebrew-enabled Vita and your own BIN/CUE dump.** This project
includes no game disc, game assets, BIOS, or saves. The VPK includes the
customized [PCSX-ReARMed](https://github.com/libretro/pcsx_rearmed)
runtime. You do not need a separate emulator.

## Compatibility

| PlayStation release | Serial | Testing |
| --- | --- | --- |
| Europe (PAL) | `SLES-03552` | Tested on a physical Vita through early scenes including North Desert, Crash, Cliff, a battle transition and Fou-Lu’s introduction. |
| USA (NTSC) | `SLUS-01324` | Region-specific hooks covered by automated tests. A full hardware run is still needed. |

Other disc revisions and regions are unsupported. Testing covers early
gameplay. **Back up your memory cards before updating.**

## Installation

1. Install `bof4.vpk` with VitaShell. To build the package yourself, see
   [Building and testing](BUILDING.md). The title ID is `BOF400001`.
2. Create `ux0:data/bof4/` and copy in the cue sheet and both raw 2352-byte
   BIN tracks. Rename the cue sheet to `Breath of Fire IV.cue`. For example:

   ```text
   ux0:data/bof4/
   ├── Breath of Fire IV.cue
   ├── Breath of Fire IV (Europe) (Track 1).bin
   └── Breath of Fire IV (Europe) (Track 2).bin
   ```

   The `FILE` entries inside the cue sheet must match the BIN filenames.
   The built-in BIOS implementation works with the tested European dump.
   You can also use your own `scph5502.bin` (Europe) or `scph5501.bin`
   (USA) in the same folder.
3. Launch **BoF IV**. If the disc fails to load, check the filenames, region,
   and `ux0:data/bof4/boot.log`.

Save through the game's normal save menu. The two European memory cards
are `SLES-03552_1.mcd` and `SLES-03552_2.mcd` in the data folder. US cards
use the `SLUS-01324` prefix. Copy both files somewhere safe with the game
closed. `options.txt` stores the Vita settings separately.

## Controls

| Input | Action |
| --- | --- |
| D-pad or left stick | Move |
| Face buttons, Start, Select, L, R | Corresponding PlayStation controls |
| Left / right half of the front touchscreen | L2 / R2 |
| Right stick up or Start + Select | Pause and open Vita options |
| Hold right stick right | Fast forward |
| Up / down, left / right in options | Select a row, change its value |
| Cross or Circle in options | Save settings and resume |
| Triangle in options | Reset **all** settings to defaults |

## Display and performance

| Display mode | Output | Visible area in original game units |
| --- | --- | --- |
| 4:3 | 640 × 480 | 320 × 240, centered with side bars |
| Widescreen | 848 × 480 | 424 × 240, adds 52 units per side |
| **Vita (default)** | **960 × 544** | **480 × 272**, adds 80 per side and 16 above and below |

Expanded views draw additional scenery. The UI stays centered, and
pre-rendered movies retain their original framing. During the
battle transition, the renderer briefly zooms into the rotating image to
cover the expanded view. The battlefield returns to your selected view.

- **Cutscene display:** **Expanded** (default), Original or Zoom. Expanded
  uses your selected display mode for supported in-engine scenes. In Vita
  and Widescreen it draws scenery behind the cinematic bars and out to the
  sides. The 4:3 view keeps the bars. Original keeps the game's framing in
  all display modes. Zoom fills the screen by cropping the top and bottom,
  shifting the crop for dialogue near either edge. It can cut off details.
  This option is independent of scene speed.
- **Scenes / Fou-Lu FPS:** Original or **30** (default). The 30 setting uses
  60 video ticks per second and lets the game process more terrain and models
  per tick. It applies to detected scripted field scenes and Fou-Lu’s
  playable fields, including movement. Battles, world maps and menus use
  the disc's timing. On PAL this can speed up movement, dialogue and
  scripted events. Audio still plays at 44.1 kHz. Choose Original here
  to restore disc timing if a sequence runs too fast or falls out of sync.
- **Output FPS:** Original, 25, 30, or **60**. The higher settings blend
  successive pictures when the source runs below the target. Original
  displays each new picture as it arrives and gives the quickest response.
  This setting controls presentation independently of Scenes / Fou-Lu FPS.
- **Reduce wobble** (on): restores half-pixel positions for textured
  polygons that match recent 3D projections.
- **Anti-aliasing** (on): averages two offset, bilinearly filtered samples
  at 960 × 544. Scaled views use bilinear filtering. Turn it off for sharper
  pixel art and text.
- **FPS counter:** Off, On, or Detailed. With a fixed target, `GAME` counts
  new source pictures and `OUT` counts presentations. The percentage
  measures emulated time against real time. Detailed also shows queued
  audio in milliseconds and `GAPS`, the number of audio buffer underruns
  since launch.

The audio queue normally holds about 104 ms. The port builds a temporary
reserve when loading the first field (up to about 440 ms) and as a random
battle approaches (about 210 ms). This lets playback continue while the
core prepares the next scene. You may see the speed percentage rise or
dip briefly, and sounds can lag behind the picture as the queue fills.

On the European disc, 50 emulated ticks usually produce 25 new gameplay
pictures per second. **`25 GAME 60 OUT 100%` means full speed with blended
output.** With original scene timing, the camera pan during Fou-Lu’s
introduction alternates between about 17 and 25 source pictures per
second. With the 30 setting, look for `30 GAME 60 OUT 100%`.
Static screens can show `0 GAME` while emulation continues.
Existing settings survive updates; newly added settings use their defaults.

Sarai's outdoor market gets extra time for tile and model drawing within
each video tick. Walking there keeps the disc's clock, including 50 Hz on
the European version. The **Scenes / Fou-Lu FPS** setting still controls
scripted scenes independently.

## Gameplay options

| Option | Choices | Default |
| --- | --- | --- |
| Fast forward | Off, 2×, 3×, 4× | 2× |
| Battle speed | 1×, 2×, 3×, 4× | 1× |
| Random battles | Off, 25%, 50%, 75%, 100% | 100% |
| EXP and Zenny, independently | 1×, 2×, 3×, 5×, 10× | 1× |

The higher active speed wins. Random battle settings change how often
movement counts toward an encounter. The game still applies its own area
checks and scripted battles. Reward multipliers apply before distribution
on the victory screen, with totals capped at 9,999,999.

## Known issues and limitations

- **Scenery at the edges:** some camera angles expose dark corners, missing
  geometry, or pop-in, especially in the desert. Try Widescreen or 4:3.
  If you see thin seams between tiles, try switching off Reduce wobble.
- **Cutscenes:** Expanded keeps the original framing for the opening
  sand flier scenes and the crater event with the dragon. These rely on
  fixed backdrops or framebuffer effects. Unrecognized masks can still leave
  bars. Some scenes, such as the campfire, intentionally fade to black
  around the characters. The night sky uses reflected clouds at the edges.
- **PS1 rendering artifacts:** the projection correction covers a subset of
  polygons. Some wobble and texture warping remain. World maps and the
  adaptive 1× view retain the original coordinate precision.
- **Motion and sharpness:** frame blending can produce faint double images
  and add up to one source frame of visual delay. Choose Original to avoid
  blending. Anti-aliasing can soften sprites and dialogue text.
- **Performance and audio:** the renderer reuses the original PlayStation
  image for the center of the world map, Sarai's market, 30 FPS scenes
  and the first sections of Cliff, the tomb and the waterfall. In Vita
  mode, the market, supported cutscenes and 30 FPS Fou-Lu fields can
  render at 480 × 272 and scale to 960 × 544 on the Vita GPU.
  This can soften scenery and text. The renderer also reuses the center
  during acceleration and when audio runs low. Occasional audio gaps are
  possible. A rising `GAPS` count during sustained play can help diagnose
  stutter. Acceleration mutes audio, skips some draws, and may fall short
  of the requested speed.
- **Test coverage:** On a Vita with the European disc, the night tint
  covered the cinematic image and the blue battle spiral filled the display
  at 960 × 544. With Expanded cutscenes, Scenes / Fou-Lu FPS at 30 and
  Output FPS at 60, a hardware replay produced 840 game frames in 28.006
  seconds during the tomb pan and flash, 990 in 32.999 seconds during
  dialogue and the scripted walk, and 780 in 26.000 seconds of player
  movement. `GAPS` stayed at zero from startup through walking.
  At both 25% and 100% encounter rates, the Cliff test reached the battle
  menu with `GAPS 0`.
  Scripted fights may start without an encounter countdown. Later areas,
  reward balance and a complete playthrough remain unverified.

When reporting a problem, include the app version, disc serial, area,
display settings, steps to reproduce it, and any relevant counter readings.
Keep disc files, BIOS images, and private save data out of issue reports.

## Origins and credits

- [plaught-armor/bof4-recomp](https://github.com/plaught-armor/bof4-recomp/tree/8906ac0181269f2f9845b8f4d2cd9e44de643fc4)
  provided the desktop project's reverse-engineering work, camera patch
  locations, and gameplay hooks adapted for the Vita. Its desktop build
  uses static recompilation to Odin. This project uses a separate C frontend
  and runtime, with its own feature set.
- [PCSX-ReARMed](https://github.com/libretro/pcsx_rearmed/tree/e18c57469424764a191275868fa292da5899cb42)
  by notaz and contributors supplies the PlayStation emulation, ARM
  recompiler, and NEON renderer. [pcsx.patch](pcsx.patch) contains the
  Vita build's changes to that pinned revision.
- [VitaSDK](https://vitasdk.org/) and [SDL2](https://github.com/libsdl-org/SDL/tree/SDL2)
  provide the toolchain, display, and audio support.
- OpenAI's **GPT-6.3 Astra** assisted with the Vita implementation,
  rendering fixes, crash diagnosis, tests, and documentation.

## License

You’re welcome to fork, change, and share this project. The original Vita
frontend (`main.c`), audio buffer (`audio.h`), frame pacing (`pacing.h`),
and `Makefile` are available under the [MIT License](LICENSE-MIT). You can
reuse those files independently by keeping the copyright and license notice.

The project as a whole remains under [GNU GPL v3](LICENSE), including
the gameplay adaptations and camera data from `bof4-recomp`. When sharing
a modified build, follow the GPL’s source and licensing requirements.
Upstream components retain their own copyright and license notices. The build
includes the [PCSX-ReARMed license](https://github.com/libretro/pcsx_rearmed/blob/e18c57469424764a191275868fa292da5899cb42/COPYING)
as `PCSX-COPYING` in the VPK.

Breath of Fire IV © Capcom. This is an unofficial fan project with no
affiliation with or endorsement from Capcom or Sony.
