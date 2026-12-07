# SuperMetroidSNESRecomp

Native recompilation of *Super Metroid* (SNES), using the
[snesrecomp](https://github.com/RetroPortingToolKit/snesrecomp) framework.
The shared engine provides the desktop launcher, build and packaging tools;
this repository provides the game's configuration, hooks and rendering.
Generated C stays in the build directory and is not committed.

The host-native HLE path is the default on every supported desktop platform.
The original game image stays unchanged. Players supply their own original
Super Metroid (Japan, USA) ROM through the launcher; releases contain compiled
game code and redistributable runtime data, with no compiler setup required.
A separate LLE source-build selection remains available for engineering
reference. See the [engine build guide](snesrecomp/docs/TITLE_BUILD.md).

## Reporting a gameplay problem

Session logs start automatically. Gameplay replay and diagnostic recording are
enabled by default through Gameplay Diagnostics in Mods and respect your saved
on/off choice. When a problem occurs, stop playing and quit normally if possible.
Zip the session's
`logs/session-*.log` and **all matching `logs/sm-replay-*` files**: `.replay`,
`.replay.sav`, `.replay.config.ini`, `.replay.mods.txt` and `.replay.mods.toml`. Older
releases name their text logs `sm-*.log`. A `.replay` alone is
insufficient. Attach `last_run_report.json` and any `crash_report_*.json` or
`crash_minidump_*.dmp` files too, before launching the game again. Include your
release version, OS, what happened and roughly when. Keep your ROM out of the ZIP.

Logs normally live beside the executable. Windows falls back to
`%TEMP%/SuperMetroidSNESRecomp/logs` if the installation is read-only. On Linux
and macOS, session logs fall back to `$XDG_STATE_HOME/SuperMetroidSNESRecomp/logs`
(normally `~/.local/state/SuperMetroidSNESRecomp/logs`), then
`/tmp/SuperMetroidSNESRecomp`. Replay fallback uses
`$TEMP/SuperMetroidSNESRecomp/logs`, then `$TMPDIR/SuperMetroidSNESRecomp/logs`
when TEMP is absent. `SM_REPLAY_DIR` selects an existing writable replay folder.
Steam and other launchers can capture console output; a local session log is
also retained. Explicit shell output redirection is preserved. `logging.ini` beside the
executable can request a console with `[Logging] Console=1`.

Each session's rolling history keeps up to one hour of inputs and settings (360 segments),
with a 256 MiB budget for machine checkpoints. Each segment contains at most
600 executions or 16 MiB of checkpoints. Frequent save/load or rewind can
shorten the history; each jump records the actual restored machine. Frame
hashing and disk writes run on a background worker with a fixed 16 MiB queue.
Slow or failed storage stops capture with an explicit log message and keeps
gameplay running. Quit normally to drain accepted records. Abrupt termination
can lose the unflushed tail; the worker flushes every 100 ms.

Capture supports the default HLE execution mode. Run-ahead suspends capture;
leave it off when collecting a report. Untick Gameplay Diagnostics to stop recording;
`SM_REPLAY_RECORD=0` (off) or `=1` (on) overrides the saved choice for one launch.
Ordinary game sessions retain normal audio and SRAM behavior.

Developers and support can use the matching engine source checkout's
`tools/replay_diagnostic.py` (Python 3.11+; `--check` needs 3.8+).
This optional tool is separate from the player package. Use the exact recording
release and platform, plus your own matching ROM:

```sh
python snesrecomp/tools/replay_diagnostic.py capture.replay --exe path/to/SuperMetroidSNESRecomp --rom path/to/sm.sfc --headless
```

Omit `--headless` to watch with the captured audio settings; `--mute` mutes a
visible reproduction. `--check` validates
records and checkpoint checksums without launching. `--until N` stops after N
completed executions. Each reproduction gets a new directory beside the logs
(or use `--work-dir`), isolated settings and SRAM, and `replay.log`. It restores
the captured widescreen/aspect/FPS/HUD and guest renderer settings, checks WRAM,
CPU, APU RAM and VRAM after every execution, and exits nonzero at the first
divergence with `replay-divergence.sav`. The final input of an interrupted
recording is executed to reproduce the fault; it is never counted as a successful
replay. `--timeout` controls the default 120-second deadline.

## Screenshots

Custom widescreen at the landing site, with energy and the minimap anchored
to the outer edges:

![Super Metroid landing site rendered in ultrawide with edge-anchored HUD](docs/images/widescreen-landing-site.png)

Tourian gameplay with energy and reserves on the left, weapons centered,
and the minimap on the right:

![Super Metroid Tourian gameplay with the widescreen renderer and populated HUD](docs/images/widescreen-tourian.jpg)

Screenshots supplied by the project owner from the custom-renderer build.

## Releases

Two additional elective mods are available in the launcher, both disabled by
default: **One-missile red doors** opens red doors with one standard missile,
and **Run by default (hold to walk)** inverts your configured Run button during
gameplay. Each has its own switch; menu controls retain their normal behavior.

Gameplay, movement, combat, map, HUD and pacing features are available under
**Mods**. Elective gameplay enhancements start disabled; correctness fixes
start enabled. See the [release notes](docs/releases/v0.4.17.md) for current
changes and [enhancement notes](docs/releases/v0.4.0.md) for feature groups. Each mod's detail area names its authors
and links to its source project. Maximum ammo capacity appears only
on pause; gameplay uses the native HUD counters.

Download the precompiled archive for Windows x64, Linux x64, macOS arm64 or macOS
x64 from this repository's Releases page. Extract the entire folder and start
the executable (on Linux, start `Run.sh`). Select your own unmodified Super
Metroid (Japan, USA) ROM and play. No compiler, Python, Rust, CMake, source or
toolchain download is needed. No ROM or saved progress is included.

Open **Mods** in the launcher to configure **Widescreen** (Fit, 16:9, 21:9 or 32:9)
and choose edge-anchored or centered HUD placement. **Presentation FPS** is a
separate mod with Auto and fixed frame-rate targets. Fresh installs enable
Widescreen with adaptive Fit; Presentation FPS and **Continuous Rooms** start off.
Saved choices are preserved. Turning all three off uses stock rendering.
Game logic retains its native timing. Widescreen expands the current room;
Continuous Rooms independently exposes adjoining rooms and secret passages,
including their animated scenery, at any aspect ratio. Within Continuous Rooms,
**Neighboring room logic** defaults On; choose Off to suspend neighboring
enemies while keeping scenery, environmental effects and door bubbles. The choice
applies when a room loads. **Room transitions** defaults to Continuous, with Native
available for the original door animation. Boss encounters still begin on entry.
**Doorway fade** offers Room lighting blend (the default), Doorway shadow, and
No fade for seamless crossings.
These features are experimental: full-game visual fidelity is not certified,
and achievable FPS depends on hardware and the scene.

The optional **Low-health alarm** mod offers Shortened and Muted modes; leave
it disabled for the original warning. Zero Mission shoulder controls can select
power bombs while in Morph Ball, using the selected hold or toggle behavior.
Optional pause time/item percentage and maximum ammo readouts occupy the lower
left and right corners of the pause screen.

In the launcher's controller settings, choose **Keyboard** for the player.
Select a binding and press a key or click the left, middle, right or either
side mouse button. **Mouse1** is left, **Mouse2** is middle and **Mouse3** is
right. For example, bind the button you use for **Shoot** to left click and
the button you use for **Item Select** to right click. Shoot fires the
weapon currently selected in the game.

**Fire missile** is a separate action in the launcher's controller settings.
It starts unbound and accepts a key, mouse button or controller binding for
Player 1's assigned device. Each press fires one standard missile when Samus
can fire and has ammunition. It keeps the selected weapon and HUD selection;
**Shoot** and **Item Select** continue to work normally. Missile input is part
of diagnostic recordings and current-build save states.

Settings and saves live beside the executable. Keep that directory
writable, and preserve your settings and `saves/` when updating. The detailed
implementation and validation record is in `docs/custom-renderer.md`.
The release procedure and profile are documented in `snesrecomp/docs/TITLE_BUILD.md`.
Host snapshots require matching runtime builds; use guest SRAM when upgrading.

## Building from source

Clone recursively and use the pinned engine's shared build command. Supply
your original ROM; generated C and declarations stay in the build directory.
Windows builds use MinGW GCC/G++, CMake and Ninja. Use one shared cache for
your SNES titles.

```sh
python snesrecomp/tools/build_game.py --title . --rom "/path/to/original.sfc" \
  --build-dir /path/to/build/game --cache /path/to/cache/snesrecomp --profile release
```

Use the optimized release profile for playtests and player builds. The quick
profile is only for private engineering work. The engine's
`tools/package_game.py` builds the optimized release profile, stages the
declared runtime payload and checks the archive. It requires committed source
and initialized, clean dependencies. See the
[engine build guide](https://github.com/RetroPortingToolKit/snesrecomp/blob/main/docs/TITLE_BUILD.md).

## Scripted progression QA

`tools/sm_progression_qa.py` drives a trace-enabled desktop build through the
local debug protocol. It uses private settings and saves, keeps audio emulation
enabled with muted output, journals controller inputs and memory writes, and
captures screenshots, WRAM and state at each waypoint. The supplied ROM is
verified and never modified. Python 3.10 or newer is required.

For private engineering only, enable gameplay controls in an optimized build
with `--define=-DSNESRECOMP_GAMEPLAY_CONTROL=ON`, then run, for example:

```sh
python tools/sm_progression_qa.py --exe build/SuperMetroidSNESRecomp.exe \
  --rom "Super Metroid (Japan, USA) (En,Ja).sfc" \
  --output _qa/equipment --landing-probe --equipment-route \
  --invincible --assist-pickups --save-each-room --station-probe
```

Room jumps use the ROM's door loader, including room-state selection, graphics,
enemies, PLMs and room ASM. Samus walks briefly after each entry. Item tests
try movement and shooting, then optionally inject a contact/shot marker into
the active item PLM; the ROM applies inventory changes and messages. The tool
waits through the message's reading delay before attempting another door.
The route was informed by the [MarcusRaven86 walkthrough](https://gamefaqs.gamespot.com/snes/588741-super-metroid/faqs/75189/down-to-brinstar)
and checked against [sm-json-data](https://github.com/vg-json-data/sm-json-data).
Room and item objects are discovered from the supplied ROM and live RAM;
neither dataset is required to run the tool.

Use `--sweep` for every accessible Zebes room, `--rooms 957d df1b` for specific
hexadecimal room headers, and `--post-boss` to inspect alternate room states.
Use `--boss-assist --boss-phase` with boss-room targets to accelerate damage
and allow explicit death-phase injection for Kraid, Phantoon and Ridley. Boss
completion requires the ROM to set a boss flag. Directly injected boss flags
in `--post-boss` are diagnostic state setup, not evidence of a boss victory.

Each output directory must be new. `report.json` records executable/ROM hashes,
options, transitions, pickup outcomes, boss assistance and failures. Unverified
pickups and uncleared bosses remain visible in the report. `--save-each-room`
retains host checkpoints for `--seed-state`; `--seed-sram` copies guest SRAM
before launch and starts it through the normal menus. `--save-probe` poisons
health after saving, reloads it, then checks that input advances the game.
Raw `.l3sn` hardware dumps are diagnostic artifacts; use `.sav` checkpoints
to restore the port's execution continuation.

Injected doors bypass traversal requirements, and test-only control-lock
normalization follows forced elevator entries. Room visits therefore establish
loader/frame coverage, not an unassisted playthrough or full-room collision
coverage. Mother Brain, the final escape and credits remain unvalidated.

## Layout

| Path | What |
| --- | --- |
| `src/` | hand-written runtime: `sm_rtl.c` (single-fiber frame driver), `sm_cpu_infra.c`, `sm_spc_player.c`, `gen_stubs.c` (HLE bodies), `main.c`, `post_mortem.c` |
| Build directory `generated/` | generated recompiled C (not committed) |
| `recomp/` | per-bank `.cfg` function boundaries and hook directives |
| `snesrecomp/` | pinned shared engine submodule |
| `tools/` | per-game helpers |

---

<p align="center">
  <sub><b>R.A.I.D. — Retro AI Development</b> · a Discord for AI-assisted retro reverse-engineering, decomp &amp; recomp</sub>
</p>

<p align="center">
  <a href="https://discord.gg/Ad9BwSzctP"><img src=".github/raid-discord.png" alt="Join the Retro AI Development (R.A.I.D.) Discord" width="200"></a>
</p>

## License

For this project's code covered by the [PolyForm Noncommercial License](LICENSE),
[PERMISSIONS.md](PERMISSIONS.md) grants standing permission for voluntary
donations, sponsorships, and advertising revenue, including support for broader
development initiatives. Payment must not buy access to the software, games
built with it, or their updates, features, or game content, including early access.

Matthew Stanley has authority from the relevant copyright holders to grant
these permissions for the project's PolyForm-covered code. Third-party
components and code explicitly licensed under other terms retain those terms.

PolyForm Noncommercial 1.0.0. See `LICENSE`. Code in this repo is original;
vendored dependencies under `third_party/` retain their own licenses.

The game ROM and any data extracted from it are **not** in this repo and are
not licensed for redistribution.
