# GB differential oracle

`make -C wsc gb-oracle` builds the GB oracle ROM with the pre-WSC GB Studio
engine, builds the WSC gamerom, and compares every config in `wsc/oracle/`
tick by tick. Today those are the town topdown walk and the PLATFORM scenes
(`platform-deeper`, `platform-path`, `platform-parallax`) plus the focused
regressions and the POINTNCLICK scene:

- `platform-deeper-ladder` uses the original ladder-release tick and checks
  that SameBoy's key-bounce emulation does not shift an input edge.
- `platform-parallax-actors` walks past the Parallax Example Elephant and Sign
  Post. Their activation is viewport-dependent, so the config opts into
  ignoring only the animation-phase fields of an actor whose activation
  differed outside the GB viewport; positions, direction and movement are
  still compared.
- `platform-path-hazard` falls into the Path to Sample Town pit, which enters
  BLANK state and runs the blank callback attached through `VM_CALL_NATIVE`.
- `topdown-npc` keeps the town player still for 240 ticks so the Pet Owner's
  update script starts, waits, draws a random direction and moves. GB and WSC
  compare every active actor's position, direction and animation; `rngSync`
  makes the two random walks identical.
- `pointnclick` drives the Player's House cursor to its right, bottom and left
  bounds and then back onto the window trigger. The final A press opens that
  trigger's dialogue, so the run covers cursor movement, clamps, trigger
  hover animation and trigger script execution. The scene has no actors, so
  there is no actor-click path to cover.

`platform.json` is the GB-only jump trace used by `gb-platform-smoke`, so
`gb-oracle` runs that one in `--platform-smoke` mode and the rest as full
comparisons.

`adventure-town` runs the Sample Town scene with its type changed to
ADVENTURE. The change comes from `variants/adventure-town.json`, not from the
template: `gbdiff` patches the same project copy it builds for the GB side and
exports a patched copy for a separate WSC gamerom build. The route slides
diagonally along the row-40 wall, climbs the corridor, interacts with the
Angry Guy script and then sweeps the lower area with diagonals. It compares
the adventure engine fields and runtime state (`adv_*`) in both screen widths.

`bounds` covers the screen-independent camera-bounds path. Its variant
(`variants/bounds.json`) gives Sample Town a custom `scrollBounds` rectangle
and adds a timer script that calls Set Camera Bounds with a wider rectangle
at tick 130. The route holds right along the open row-41 corridor, so the
camera first clamps to the scene's rectangle (right edge 240 px) and then to
the script's rectangle (right edge 320 px). At 160 px the run compares scroll
with GB directly. At 224 px `cameraBounds` in the config lists the two
rectangles and their `fromTick`; `gbdiff` derives the expected WSC scroll as
`clamp(GB camera centre - 112, left, max(left, right - 224))` (and the
144-px equivalent for Y) instead of comparing against GB's 160 px clamp.

`save-load` is a two-run comparison. Both runs boot the title screen. The
`save-title` variant points the title's New Game branch at the Cave save
point. Run 1 selects New Game, interacts with the save point and writes its
platform-specific SRAM; run 2 starts with that SRAM, selects Continue and
loads it. Player, actor and script variable state is compared in both runs,
including the ticks after the load. A run is:

```json
{"name": "save", "ticks": 260, "frames": 6000,
 "input": "inputs/save-save.txt", "save": "run1"}
```

`save` writes `<side>-<stem>.sram` under the config's work directory and
`load` reads it back. `gbdiff` passes the file through `wsrun --sram-out` /
`--sram-in`.

`game_time` is reset inside the scene-change and load exception handlers, but
the handler itself is not a completed engine tick. `gbdiff` therefore samples
every run with `wsrun --tick-gate` on `vm_exception_code`: a tick change seen
while an exception is in progress is dropped, and the next change after the
handler ends is recorded. Both sides then compare the first complete tick of
the new scene (and, for the load run, the first complete tick after the load)
rather than a frame boundary inside the handler.

`shmup-cull` is a 160 px Space Battle route with an A-button player bullet.
Its variant slows the shooter auto-scroll to `16` subpixels per tick so the
bullet reaches the 20-tile right-hand cull edge while it still has lifetime
left; this is the C25 culling path. Reverting the culling fix to the physical
28-tile device width makes this config diverge at 160 px.

Every WSC comparison runs in both logical screen widths by default:
`"screenWidth": "both"` runs 160 px and 224 px. `wsrun --screen-width 160` patches the byte
after the boot id in the gamerom's `WSCBOOT` ROM slot, so the engine starts
with a GB-sized viewport before it loads its first scene. In 160 px mode
`gbdiff` additionally compares `camera_x`, `camera_y`, `scroll_x` and
`scroll_y`, and it does not ignore off-screen activation or viewport-caused
animation phases: the WSC viewport is now identical to the GB one, so any
such difference is a real bug. The 224 px run keeps the older exclusions.

`shmup.json` is the Space Battle SHMUP comparison (movement, screen clamps,
auto-scroll, enemy scripts, projectiles and the player hit). It sets
`"screenWidth": 160` because the scene's `shooter_dest`, player clamp, actor
activation window and projectile culling are all defined by the GB's 160 px
viewport and would change on the native 224 px WSC playfield.

Vertical configs set `"orientation": "vertical"` instead of `screenWidth`.
They boot through `wsrun --orientation vertical` (logical 144x224) and print
`[144x224]`. `gbdiff` does not compare raw camera/scroll in that mode: it
derives the expected `scroll_x`/`scroll_y` from the GB camera and the scene
rectangle with the 144x224 clamp, and it requires activation to match only
in the intersection of the GB 160x144 and WSC 144x224 viewports. `wscInput`
names a separate input file whose d-pad presses use the vertical Y pad
(logical up/right/down/left = Y2/Y3/Y4/Y1), while the GB side uses `input`.
`vertical-topdown.json` uses the row-41 Sample Town topdown route
(`inputs/topdown.txt`). The 144x224 viewport activates its walking Pet Owner
NPC at a different tick from GB, so that one actor opts out of only the
activation-dependent fields in an explicit entry:

```json
{"category": "actor_fields", "actor": 9, "name": "Pet Owner",
 "fields": ["x", "y", "dir", "frame", "animation"],
 "why": "its update script starts at activation ..."}
```

Every other actor field, the player, camera clamp and scripts are still
compared on every tick; `move_speed` for Pet Owner is compared too.
`vertical-platform.json` keeps the full 800-tick Deeper Underground route.

`ui-layout` is the runtime UI layout comparison. Its variant appends a three-line
dialogue, a yes/no choice and a three-item right-half menu to the Player's
House scene script. It runs at 160 px only: the GB compiler emits the old
20x18 clear/move/scroll sequence, the WSC compiler emits
`VM_OVERLAY_TEXT_LAYOUT`, and the resulting overlay position, text buffer and
VWF state must agree with GB. The config sets `"compare.textBytes": 64` and
`"uiWhenSettled": true`. The GB core runs the post-wait part of a modal loop
inside the same libretro frame, while the WSC `hal_wait_vblank()` returns on
line 145 (see C12a), one frame past the core's run boundary. Work done after a
modal wait is therefore sampled one frame later on WSC. `uiWhenSettled`
compares the UI fields only on ticks where both windows are at their
destination, the text is drawn and that state is still present at the next
sample; it compares the layout result, not the transient trace phase. The
pinned GB engine does not export the text cursor pointer, so the comparison
uses `ui_text_data` (formatted text, up to NUL), `text_drawn`,
`text_draw_speed`, `current_text_speed`, `vwf_current_mask`,
`vwf_current_rotate`, `vwf_direction` and `vwf_current_font_idx` instead.

`make -C wsc vertical-visual` and `make -C wsc vertical-switch` run the frame
checks. `wsc/tools/vertical_visual.py` captures the physical 224x144 frame,
rotates it back with `logical x = physical y`, `logical y = 223 - physical x`
and compares it byte for byte with `boot_oracle.py` + `ref_render.py` at a
logical 144x224 size. The camera/scroll come from the RAM dump and every
actor's position/frame/active flag is read from RAM too.
`wsc/tools/vertical_switch.py` boots boot id 20 (the town scene with the C35
script), checks a frame in each phase and compares the world state at tick
150 with boot id 21, a no-switch control scene with the same tick sequence. It
repeats the run at 160 px and reads `hal_screen_w_px` in every phase to check
that horizontal -> vertical -> horizontal returns to 160 px, not 224 px.

The comparison front end is `wsc/tools/gbdiff.py`. Each `*.json` here selects
the start scene, tick count, input script and the explicit intended
differences. `inputs/*.txt` lines are `TICK BUTTONS` (tick-relative, not
emulator frames; multiple buttons are comma-separated).

A config can add `"variant": "<name>"`. Variants live in `variants/<name>.json`
as a JSON list of `{"file", "path", "value"}` edits. `file` is relative to
the template's `project/` data directory, `path` is a dot-separated JSON path
(numeric segments index arrays, a final `-` appends), and `value` is the new
JSON value. For example, `adventure-town.json` sets
`scenes/town/sample_town/scene.gbsres` path `type` to `"ADVENTURE"` and
appends non-default `adv_*` engine field values to
`engine_field_values.gbsres`.

With a variant, gbdiff applies the edits to its temporary GB project copy
before the CLI builds the GB ROM. For WSC it writes a separate project copy
under `wsc/build/variants/<name>/project`, exports it with
`wsc/export/run.sh`'s `TEMPLATE` override into
`wsc/build/variants/<name>/export`, and builds that export with its own
`BUILDDIR`, `GEN_DIR` and `ROM` under the same directory. The normal
gamerom (`wsc/gamerom/gamerom.wsc`, `wsc/build/gamerom`, `wsc/build/export`)
is not touched by a variant. The GB ROM cache key includes the variant file's
SHA-256, so editing a variant rebuilds the GB ROM; the WSC export is skipped
until the variant digest changes, while `make` still relinks when engine
sources change.

Screen width is selected with the gamerom's `WSCBOOT` slot: byte 7 is the
boot id and byte 8 the logical width in pixels (0 keeps the exported
bootstrap's width, 224 forces full width). The engine calls
`hal_screen_set_width()` from `wsc_boot_select()`, before the first scene, so
`hal_screen_w*`, the scroll padding/refresh sizes, camera and actor activation
all see the selected width. The WSC display itself stays 224 px wide; a
160 px logical screen is centred and only that region needs to be correct.

Platform configs add the state-machine/velocity symbols to `playerFields`
(`plat_vel_x`, `plat_vel_y`, `plat_state`, `plat_grounded`, jump/ladder
counters, and so on). SHMUP adds `shooter_scroll_speed`,
`shooter_reached_end`, `shooter_dest`, `shooter_direction` and
`player_iframes`; POINTNCLICK adds `last_hit_trigger`; ADVENTURE adds the
`adv_*` engine fields and runtime state (walk/run/knockback/dash/push
configuration, velocity, state, attached-actor tracking and timers). Their
sizes are listed in `STATE_FIELDS` in `gbdiff.py` and resolved from each
side's own symbol table, like the existing player fields. A config with `"variableIndices"` compares those 16-bit words of
`script_memory` on every tick. The `save-load` config compares words 0-39,
which covers the menu and save-point local variables. A config with
`projectileFields` walks `projectiles_active_head` on both sides and compares
each active projectile's position, delta, frame and remaining lifetime; the
`projectile_t`/`projectile_def_t` offsets come from the same compiled
offsetof probe as the actor layout.

Parallax configs add `parallaxFields`: `scx`, `shadow_scx`, `next_y`, `shift`,
`start_tile` and `tile_height` for each of the three `parallax_rows` bands.
At 160 px every value is compared with the GB band state directly. At 224 px
the WSC viewport is 64 px wider, so `scx`/`shadow_scx` are legitimately
viewport-relative. `gbdiff` derives the expected WSC scroll from the GB
`scroll_x` and `image_width`: `clamp(gb_scroll_x - 32, 0, image_width - 224)`
(or the centred origin for a scene narrower than 224), applies the GB band
`shift`, and compares that with the WSC band value. The five width-independent
band fields are still compared raw with GB. The live `scx` at 160 px is one
trace sample behind GB because the WSC trace lands after the vblank latch
copy and the GB trace before it; the comparison follows that latch.

`make -C wsc parallax-visual` is the independent hardware-path check. It
captures GB and WSC frames at ticks 100, 200 and 300 in 160 px mode and
compares each band's background against the GB reference render by
cross-correlating binary horizontal-edge maps. A wrong or missing screen-1
scroll write moves that band's best offset away from 0 even though the
engine RAM (and therefore `gbdiff`) still matches. It also scans 50
consecutive idle boot-scene frames (600..649) and requires each frame's sky
rows to be unchanged from the previous frame, which catches a screen-1
scroll write from the frame loop that drifts past the line-0 match on one
frame out of every six or seven.

Script banks are numbered from 1 (`s2c_bank1`, ...) by `s2c.py`, and the
zero slot in `vm_bank_base()`'s table is unused, so the engine's `.bank`
presence tests keep the GB meaning of "bank 0 = no script". The town and
path scenes have actors with update/interact scripts, so those scripts run on
WSC exactly as they do on GB.

A config with `"rngSync": true` copies the GB `__rand_seed` value at tick 1
into the WSC `__rand_seed` RAM word with a `wsrun --poke` before the first
counted frame. The WSC `randw()` uses GBDK-2020 4.5.0's 16-bit LCG
(`X = 17*X + 0x5C93`) and returns it byte-swapped like GBDK's assembly, so
the `VM_RAND` results match. No RNG is consumed before the first waited
script, so the copied state stays aligned.

## What it builds

- GB compiler and engine: both come from the same pinned revision
  `b242ab79fd8a6aa0fe41d43b51a345685b11f9c3`. `gbdiff` extracts that
  revision under `wsc/build/gb-cli/<revision>/repo`, symlinks the checkout's
  `node_modules`, and builds its CLI once (cached). The GB ROM is built by
  that CLI, so the GB side keeps the pinned compiler's screen-subtracted
  bounds while the WSC side uses the current compiler's raw rectangles.
- GB engine: `b242ab79fd8a6aa0fe41d43b51a345685b11f9c3`, the last
  `appData/engine/gbvm` revision before the WSC port. The pinned CLI's own
  engine is used directly; no local-engine overlay or WSC stubs are needed.
- GBDK: GBDK-2020 4.5.0, SHA-256
  `d7857a5f6d135ee4c249043ca26aad9f2ec8ab5d4106d97720d404114f42605c`.
- GB emulator: SameBoy libretro, commit
  `aa158a889a48b538a0302873704a34577c8eb67d`, fetched by
  `wsc/tools/wsrun/fetch-gb-core.sh`. The fetch script disables SameBoy's key
  contact-bounce emulation in the libretro front end; bounce holds a released
  key for a pseudo-random number of frames and makes an input edge land on a
  different game tick than on WSC.
- WSC emulator: the pinned beetle-wswan core already used by `wsrun`.
- Native table: `s2c.py` emits `vm_native_fns[]` from the script's native
  symbols (`wait_frames`, `camera_shake_frames`, `plat_callback_attach`) in the
  same order as the bytecode indexes. Entries are far function pointers on
  WSC. The table is guarded by `GBVM_ENGINE_HANDLERS`, so data-only ROMs
  (datarom) can convert the same scripts without linking the VM.
- Script banks: `s2c.py` packs converted scripts into banks numbered from 1.
  `d2c.py` writes those numbers into every generated `far_ptr_t` and
  `D2C_BANK_LIST`, and the gamerom/datarom `vm_bank_base()` tables reserve
  slot 0 for "no script".

## APU write trace

`make -C wsc apu-oracle` runs `wsc/tools/apu_oracle.py` over every config in
`wsc/oracle/apu/`. It compares the C hUGE port's virtual APU writes with the
real GB driver's NRxx writes, one hUGE song tick (one `hUGE_dosound` call) at
a time. GB writes come from SameBoy's write-memory callback (patched in by
`wsc/tools/wsrun/fetch-gb-core.sh` and grouped by the driver's own counter
byte); WSC writes come from the port's RAM log. Both sides emit a marker for
`hUGE_init`, so boot/title music is skipped and the comparison starts at the
selected song marker. The song configs compare 2000 ticks each:
`outside.json` (Rulz_Outside), `underground.json` (Rulz_UndergroundCave),
`intro.json` (Rulz_Intro) and `lightmood.json` (Rulz_LightMood).
`change-stop.json` uses `variants/apu-change.json` to replace Sample Town's
scene script with Play Outside -> Wait 60 -> Play EchoExample -> Wait 300 ->
Stop, then compares every tick from the EchoExample marker to the stop cut.

## Addresses and layouts

No RAM address is hard-coded. GB addresses come from the linker `.noi`, WSC
addresses from the ELF symbol table. CGB WRAM is mapped to SameBoy's 8-bank
dump (C000-CFFF is bank 0, D000-DFFF is bank 1, the GBDK default).

Struct offsets are compiled at run time by the real toolchains: an
`offsetof(actor_t, ...)` probe is assembled with SDCC (GB) and compiled with
gcc-ia16 (WSC). This is why the two actor layouts differ (56 vs 68 bytes).

## Audio oracle (`make -C wsc audio-oracle`)

`tools/audio_oracle.py` runs a project variant in both cores with wsrun's
WAV capture and compares one 1/64 s driver-tick window at a time:

* **Pitch** is compared as the scale between the two normalised
  autocorrelation curves. That avoids choosing an octave from a complex
  wavetable instrument, while still moving every autocorrelation peak by the
  frequency ratio (a 2% pitch error is measured as 2%). The search covers
  scale 0.6..1.4, so the GB pulse formula (26.8% high) is outside tolerance.
* **Amplitude** is the mean-removed RMS of the tick, compared in dB after one
  global gain fit. Note-edge ticks (a 1/64 s window that straddles a DAC
  start or cut) and ticks below 10% of peak are excluded; the interior of
  every note is compared.

Tolerances are stated in `tools/audio_oracle.py`: pitch median <= 3% and
95th percentile <= 6%; amplitude median <= 1.5 dB and 95th percentile <=
3 dB. Noise channels are envelope-only, because their "fundamental" is the
LFSR clock rather than a musical pitch. Solo runs use `EVENT_MUTE_CHANNEL`;
the shared-channel run keeps music on duty 2 while effect 0 takes that
channel over.

`wsc/oracle/audio/` holds the song, solo, effect and shared-channel configs;
`wsc/oracle/variants/audio-*.json` are the Sample Town script variants they
use. `outside` is Rulz_Outside (wave instruments and noise); `drums` is
Tronimal_DrumsExample (noise drums). Effect 0, 4 and 7 are from the bundled
Tronimal sound-effect asset; effect 0 interrupts duty-2 music.
