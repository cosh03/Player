<p align="center"><a href="https://github.com/cosh03/pspurp"><img src="https://raw.githubusercontent.com/cosh03/pspurp/main/assets/brand/pspurp-logo-horizontal-2x.png" width="568" alt="PSPURP – PSP Ultimate Revival Project"></a></p>

# PSPURP – EasyRPG Player for PSP

**RPG Maker 2000/2003 on PSP via EasyRPG.** Play RPG Maker 2000 and 2003 games (Yume Nikki and other
freeware classics) on a custom firmware PSP. This is the PSP build of
[EasyRPG Player](https://github.com/EasyRPG/Player) used by PSPURP: PSP homebrew, tested on real hardware.

This file documents the `psp-pspurp` branch of [cosh03/Player](https://github.com/cosh03/Player/tree/psp-pspurp).
The rest of the repository is upstream EasyRPG Player; see [README.md](README.md) for the project itself.

## Part of PSPURP

PSPURP (PSP Ultimate Revival Project) turns a custom-firmware PSP into a pocket player for indie and
homebrew game engines. The desktop app imports games (folders, zips, itch.io downloads), converts them
for the PSP and syncs them to the Memory Stick; on the PSP a cover launcher starts each game in the right
player and comes back when you quit. Website: **https://pspurp.quire-studio.com**

| Component | Repo |
|---|---|
| Desktop app (Windows/Linux) | [cosh03/pspurp](https://github.com/cosh03/pspurp) |
| PSP cover launcher | [cosh03/pspurp-launcher](https://github.com/cosh03/pspurp-launcher) |
| HOME-menu plugin (PRO/ARK) | [cosh03/pspurp-menu](https://github.com/cosh03/pspurp-menu) |
| RPG Maker 2000/2003 (EasyRPG Player fork) | [cosh03/Player, branch psp-pspurp](https://github.com/cosh03/Player/tree/psp-pspurp) |
| PICO-8 (FAKE-08 fork) | [cosh03/fake-08, branch psp](https://github.com/cosh03/fake-08/tree/psp) |
| TIC-80 | [cosh03/pspurp-tic80](https://github.com/cosh03/pspurp-tic80) |
| LÖVE (love2d) | [cosh03/pspurp-love](https://github.com/cosh03/pspurp-love) |
| Bitsy | [cosh03/pspurp-bitsy](https://github.com/cosh03/pspurp-bitsy) |
| Adventure Game Studio (AGS fork) | [cosh03/pspurp-ags, branch psp](https://github.com/cosh03/pspurp-ags/tree/psp) |
| GBA/GB/GBC/NES via RetroArch | [cosh03/pspurp-retro](https://github.com/cosh03/pspurp-retro) |
| PSPLink fork (USB debugging) | [cosh03/psplinkusb, branch pspurp](https://github.com/cosh03/psplinkusb/tree/pspurp) |
| Community backend | [cosh03/pspurp-community](https://github.com/cosh03/pspurp-community) |

Most people never build this repo: the PSPURP app ships a tested build and installs it on the Memory
Stick for you. Download the app from the [PSPURP releases](https://github.com/cosh03/pspurp/releases).

In PSPURP this player runs every RPG Maker game: either as a per-game EBOOT with its own XMB icon, or as
the shared player `PSP/GAME/PSPURP/players/easyrpg/` that the cover launcher starts.

## Status and compatibility

Honest summary as of December 2026:

- **Tested on real hardware** (the owner's CFW PSP, PRO firmware): Yume Nikki, Reliquary and several
  other free RPG Maker 2000/2003 games (Kidnapped, Ako, Space Funeral, Sky and Flare, ...) play, and
  sleep/resume works (music and loading keep going after a resume). Other custom firmware (ME, ARK) is
  expected to work but has not been tested by us.
- Large-memory mode is used on 64 MB models (PSP-2000/3000/Street/Go).
- The whole program is loaded into RAM: on a PSP-1000 only a few MB are left for the game, so very large
  games may run out of memory. The slim build (below) leaves more room.
- MIDI uses the built-in FM synth (FmMidi), capped at 16 voices; MP3 and Ogg Vorbis decoders are left out
  of the slim build. The PSPURP app converts MP3/Ogg music to WAV at import time.
- Fonts: the slim build drops the WenQuanYi/Baekmuk CJK fonts; the full build keeps them.
- Not supported: FluidSynth/WildMidi MIDI, native MIDI devices.
- Known open issue: a truncated `RPG_RT.ldb` hangs in liblcf instead of showing an error.

## What this fork changes

On top of the PSP port by xeonliu (see credits), the `psp-pspurp` commits add:

- **Real-hardware fixes:** a correct import table (every ThreadMan/Utils stub linked in the first pass,
  verified by `builds/psp/check-imports.py`; before this, LwMutex-based FILE/DIR locks never linked),
  1 MB out-of-memory reserve, smaller caches, pixman without TLS, 333 MHz at start.
- **Audio for a 333 MHz single-precision CPU:** 22 050 Hz mixer with 512-sample blocks, fixed-point
  SpeexDSP resampling, MIDI synthesised at 22 050 Hz with a 16-voice cap, the mixer yields when over
  budget, audio threads never log.
- **Faster screen transitions:** the mosaic transition writes pixels directly instead of one FillRect per
  pixel (the "go to sleep" scene in Yume Nikki went from minutes to seconds; not PSP-specific).
- **Controls:** Western defaults (Cross = confirm, Circle = cancel); the swap options are hidden because
  they did not relabel the menus. Analog stick movement (`Input/MoveWith` = both, dpad or stick).
- **Quick save:** Select + R opens Quick save / Quick load / Save to slot, in every game (including games
  that disable saving), only when the game is "at rest" (on the map, no message, event, battle or fade).
- **Autosave** (on by default, `Player/Autosave` in config.ini): one slot, written on map change, after a
  won battle, every 5 minutes and on exit, shown as "Autosave" in the Load screen.
- **PSPURP launch protocol:** `argv[1]` = game folder, `argv[2]` = EBOOT to return to on quit
  (`none` = XMB). With no arguments the player behaves as before (game next to the EBOOT, or the game
  browser). On quit it chain-loads the return EBOOT through `kernel_functions.prx` and passes
  `pspurp-return=<quit|error|home|oom>`.
- **One way out:** every exit (title Shutdown, HOME, errors, out of memory, `abort`/`assert`) goes through
  `psp_leave()` (`src/platform/psp/leave.h`); HOME → Yes always exits to the XMB.
- **`lastrun.log`** next to the game: start, milestones and the exit reason, written with `sceIo`
  without a held handle, so it survives crashes. The PSPURP app reads it to explain failures.
- Large-memory mode on 64 MB models and a fast-forward catch-up cap.

## Building

You need the [pspdev](https://github.com/pspdev/pspdev) toolchain (`PSPDEV` set, its `bin/` on `PATH`)
on a Linux build host, plus a host C++ compiler, CMake, Ninja and python3.

```sh
builds/psp/build-deps.sh          # inih, ICU, liblcf, lhasa, SpeexDSP (fixed point), libsndfile, json into $PSPDEV/psp
```

Full build (all features, see [docs/BUILDING.md](docs/BUILDING.md#playstation-portable-psp)):

```sh
cmake -S . -B build-psp -G Ninja -DCMAKE_TOOLCHAIN_FILE=builds/psp/PspToolchain.cmake \
  -DBUILD_SHARED_LIBS=OFF -DPLAYER_BUILD_LIBLCF=OFF -DPLAYER_AUDIO_RESAMPLER=speexdsp
cmake --build build-psp
```

Slim build used by PSPURP (`-Os`, no FreeType/HarfBuzz/MP3/Ogg/Opus/XMP/CJK fonts; EBOOT about 8 MB
instead of 14 MB, `.text` 10.3 → 5.5 MB): see `builds/psp/slim.sh` (it uses
`builds/psp/PspSlimToolchain.cmake`; adjust the paths at the top for your machine).

Always check the import table of a new EBOOT:

```sh
unpack-pbp build-psp/psp/EBOOT.PBP
python3 builds/psp/check-imports.py DATA.PSP psp-objdump
```

The result is `build-psp/psp/EBOOT.PBP` plus an unstripped `easyrpg-player-symbols.elf` for
`psp-addr2line`. Standalone use: put the EBOOT in `ms0:/PSP/GAME/<name>/` next to the game files
(`RPG_RT.ldb`, `RPG_RT.lmt`, ...).

## Testing

- **PPSSPP:** fine for menus, logic and crashes, but it is far more forgiving than hardware: it allows
  unaligned memory access, has more CPU headroom and hides import-table mistakes. Choose the PSP model
  in PPSSPP's settings (PSP-1000 for the tightest memory).
- **Real hardware with PSPLink:** the [PSPURP PSPLink fork](https://github.com/cosh03/psplinkusb/tree/pspurp)
  runs the EBOOT over USB and gives crash addresses; map them to `file:line` with
  `psp-addr2line -e easyrpg-player-symbols.elf <address>`.
- `-DPLAYER_PSP_AUDIO_STATS=ON` writes `audio-stats.txt` (mixing time per block, output underruns).
- Read `lastrun.log` in the game folder after any run.

## Based on / credits

- **[EasyRPG Player](https://github.com/EasyRPG/Player)** by the [EasyRPG Project](https://easyrpg.org/)
  and its contributors (see [docs/AUTHORS.md](docs/AUTHORS.md)): the RPG Maker 2000/2003 interpreter
  and [liblcf](https://github.com/EasyRPG/liblcf). Everything that makes games run is theirs.
- **PSP port by [xeonliu](https://github.com/xeonliu/Player)** (EasyRPG
  [PR #3704](https://github.com/EasyRPG/Player/pull/3704)): the original pspdev build, PSP platform
  layer and release CI that this branch starts from.
- [pspdev](https://github.com/pspdev) toolchain and PSPSDK.
- The FM MIDI synth (FmMidi), SpeexDSP, ICU, pixman, libsndfile and the other libraries listed in
  upstream's documentation.

Fixes here that are not PSP-specific (e.g. the mosaic transition) are meant to go back upstream.

## License

GNU General Public License v3.0 or later, the same as upstream EasyRPG Player: see [COPYING](COPYING).
The PSP changes on this branch are Copyright (c) 2026 PSPURP contributors, under the same licence; upstream
copyright notices are unchanged.
