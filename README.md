# Final Fantasy 7

## Playing

Internal resolution starts at 4x. Choose a different scale in Settings.
Hardware and memory limits may reduce the effective scale. Automatic Disc
Switching is on by default when all three images are configured. See
[DISC.md](DISC.md).

**Instant Memory Cards** is on by default under **Mods > Quality of Life**.
It speeds up card checks, loading and saving while keeping the usual files and
overwrite prompts. Turn it off for original card timing. Cards with multi-block
files use the original card handling. **Seamless Loading** controls area and
battle transitions separately.

Players can download the [Windows release](https://github.com/mstan/Final-Fantasy-VII/releases)
and select their original USA disc images in the launcher.

<!-- retcomm-readme-metrics -->
[![GitHub downloads (all assets, all releases)](https://img.shields.io/github/downloads/TechnicallyComputers/Final-Fantasy-VII/total)](https://github.com/TechnicallyComputers/Final-Fantasy-VII/releases)
[![GitHub downloads (latest release)](https://img.shields.io/github/downloads/TechnicallyComputers/Final-Fantasy-VII/latest/total)](https://github.com/TechnicallyComputers/Final-Fantasy-VII/releases/latest)
[![GitHub release](https://img.shields.io/github/v/release/TechnicallyComputers/Final-Fantasy-VII)](https://github.com/TechnicallyComputers/Final-Fantasy-VII/releases/latest)
<!-- /retcomm-readme-metrics -->

<!-- retcomm-readme-boxart -->
<p align="center">
  <img src="launcher_assets/img/boxart.png" alt="Final Fantasy 7 box art" width="280">
</p>
<!-- /retcomm-readme-boxart -->

Static recompilation of **Final Fantasy 7** built on
[psxrecomp](https://github.com/mstan/psxrecomp) and
[recomp-ui](https://github.com/mstan/recomp-ui).

The Western release of Final Fantasy VII (released as Final Fantasy VII International in Japan) included additional elements and alterations, such as streamlining of the menu and Materia system, reducing the health of enemies, new visual cues to help with navigation across the world map, and additional cutscenes relating to Cloud's past.

| | |
|---|---|
| Players | 1 |
| Region | USA |
| Publisher | Square Enix |
| Year | 1997 |

Scaffolded with the New Project Layout. See
`psxrecomp/docs/GAME_PROJECT_SETUP.md` for the full flow.

## Symbols and source-level modding

The recompiled C is generated from the disc, so out of the box every function
is named `func_800257CC`. `symbols.toml` and `symbols_overlays.toml` put names
back on ~1,100 of them, imported from the
[ff7-decomp](https://github.com/Xeeynamo/ff7-decomp) symbol map by Xeeynamo and
contributors — see `THIRD_PARTY_ATTRIBUTION.md` for provenance, licence status,
and what may and may not be taken from that project. **Their source is not used
here and must not be merged**; only the address tables were read.

```sh
python3 tools/import_decomp_symbols.py                    # refresh from the pinned commit
python3 tools/import_decomp_symbols.py --verify-generated  # corroborate against our own codegen
python3 tools/sync_symbols.py                             # maps -> psx_symbols.h
python3 tools/sync_symbols.py --check-hooks               # game.toml agrees with the map
```

Host and mod code addresses functions by name — `PSX_FN_SetupGamepad`, not a
hex literal. Setting `hook = true` on an entry makes the recompiler emit a
`psx_mod_function_entry()` call at that function; `src/ff7_mods.c` registers
trusted plugin callbacks against them, and `game.toml`'s address list is
derived from the map rather than hand-maintained.

Imported names are `status = "contextual"` — evidence-backed but **not verified
by us**. The default-off *Hook Trace (developer)* feature in the Mods list is
how you promote one: arm it, do the thing the name claims to describe, and see
whether the call fires.

## Playtest Diagnostics

In **Mods > Playtest Diagnostics**, enable **Input Recording** to capture a bug
for offline gameplay replay, and optionally enable **Input Display**. Quit
normally, then zip the complete session under `saves/diagnostics/`; the latest
path is also listed in `diagnostics-location.txt` beside the executable.
Recording defaults on and the display defaults off. Saved choices take precedence.
Sessions contain inputs and starting saves/settings. No audio or video is recorded. See
[collection, storage, sharing and replay instructions](docs/DIAGNOSTICS.md).

## Legal

You must own the original game. Disc images under `disc/` are gitignored and
must never be committed. The default is the bundled OpenBIOS. The optional retail backend requires
your own matching BIOS image.

Default app icon: `assets/psxrecomp.ico` (and `.png` / `.svg`) — Retro-themed controller mark from `psxrecomp/assets/`. Windows builds embed it via `APP_ICON`.

Optional box art under `launcher_assets/img/` may come from
[libretro-thumbnails](https://github.com/libretro-thumbnails/libretro-thumbnails)
(`Named_Boxarts`); see `BOXART_SOURCE.txt` when present.

## Building from source

Use Python 3.11 or newer and the shared PSX developer toolchain. Supply the
original disc image and the developer BIOS input for the compiled retail
backend. Generated sources stay under build/generated/game.

```bash
git submodule update --init --recursive
python3 psxrecomp/tools/title.py build --project-root . --mode release --disc "disc/Final Fantasy VII (USA) (Disc 1).cue" --bios /path/to/SCPH1001.bin
python3 psxrecomp/tools/package_title_release.py package --root . --channel public --platform windows --bios /path/to/SCPH1001.bin
```

## Symbols

Progressive map: `symbols.toml` → `python3 tools/sync_symbols.py` →
`psx_symbols.h` (`PSX_FN_*`). See `psxrecomp/docs/SYMBOLS.md`.

## Framework pins

Git records the revisions for `psxrecomp`, `recomp-ui` and their dependencies.
Keep `framework_pins.txt` in sync with the submodule commits. Bump submodules deliberately — do not float on `main`/`master`
in release CI.

<!-- retcomm-readme-raid -->
---

<p align="center">
  <sub><b>R.A.I.D. — Retro AI Development</b> · a Discord for AI-assisted retro reverse-engineering, decomp &amp; recomp</sub>
</p>

<p align="center">
  <a href="https://discord.gg/Ad9BwSzctP"><img src=".github/raid-discord.png" alt="Join the Retro AI Development (R.A.I.D.) Discord" width="200"></a>
</p>
<!-- /retcomm-readme-raid -->
