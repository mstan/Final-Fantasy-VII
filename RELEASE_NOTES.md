# 0.2.0

**Choose your Windows edition.** The regular ZIP includes the new display controls. The **speedrun** ZIP keeps the original 4:3 picture and continuous input recording. Use the matching speedrun build for playback.

In the regular edition, **Settings > Display > Base aspect ratio** controls the shape of the original picture. Choose 4:3 (default), 10:7, 8:7 or Custom. For a custom ratio, enter a width and height such as `3:2`.

- **Mods > Graphics > Widescreen** adds scenery while preserving the selected proportions. Fit to screen now follows ultrawide windows. Fixed 16:9 remains available.
- **Background edges** defaults to black borders when a field runs out of artwork. Stretch edges extends the outermost columns into the gap and can produce visible streaks.
- **Active Picture** uses the same 224-line crop with Widescreen on or off. Try 10:7 with this option enabled for square pixels in 320 x 224 scenes.

Extract the ZIP, open **Final_Fantasy_7.exe** and select your original US disc image. Keep your existing memory cards and settings when updating.

# 0.1.14

**Instant Memory Cards** is on by default. Find it under **Mods > Quality of Life** and turn it off for original card timing.

- Browse a full card, load a file and save with shorter waits.
- Keep using both memory card slots and the usual overwrite prompt. Saves made with the mod on still load with it off.
- Cards containing multi-block files use the original card handling. Area and battle transitions still have their own **Seamless Loading** setting.

Extract the ZIP, open **Final_Fantasy_7.exe** and select your original US disc image. Keep your existing memory cards and settings when updating.

# 0.1.13

- With Widescreen off, **Mods > Graphics > 4:3 Active Picture** fits the middle 224 lines to the 4:3 frame. Turn it off to see all 240 lines. Widescreen still defaults to Fit to screen.
- The default audio buffer is now 70 ms, down from 180 ms. Saved settings take priority. If you hear crackling or gaps, raise **Audio buffer (milliseconds)** in Settings.
- With Widescreen on, the battle swirl and the opening of the battle fill the whole picture, from the field or the world map.
- Enable **Mods > Quality of Life > Instant Text** to reveal a full dialogue page as the box opens. You still advance each page and answer choices yourself.
- **Seamless Loading** also shortens the battle swirl: it plays complete, faster, and fades into battle. Turn it off for the original swirl. Instant Text and Seamless Loading both start off.

Open **Final_Fantasy_7.exe** and select your original US disc image. Keep your existing memory cards and settings when updating.

# 0.1.12

- Widescreen now shows more of the painted scenery on field maps and keeps battle floors visible during the opening camera turn. Narrow maps keep their original proportions.
- Try **Mods > Quality of Life > Seamless Loading** to shorten area changes and battle loads. This experimental option starts off. Movies, music and battle entrances keep their original speed.
- Accelerated BIOS startup no longer fills the playback queue with sound from the boot sequence. Playtest Diagnostics now records audio queue and controller timing to help investigate late cues and button response.
- Selecting a disc outside the game folder keeps that image available to the loader. Matching discs beside it can be used for automatic disc changes.

Open **Final_Fantasy_7.exe** and select your original US disc image. Keep your existing memory cards and settings when updating. Input recording defaults on for new profiles. You can change it under **Mods > Playtest Diagnostics**.

# 0.1.11

Add the optional Playtest Diagnostics mod, using the shared PSXRecomp gameplay
input recorder and verified offline replay helper. Input Recording and Input
Display are separate controls and default off in public releases.

To collect a bug, open **Mods > Playtest Diagnostics**, enable **Input
Recording** and optionally **Input Display**, then reproduce it and quit
normally. **L3 + R3** marks an incident and requests a screenshot. Zip the
entire `saves/diagnostics/session-<timestamp>/` folder; `diagnostics-location.txt`
beside the executable identifies the latest location. If the game folder is
read-only, sessions fall back to
`%TEMP%/psxrecomp-diagnostics/SCUS-94163/`. Send the ZIP or a private download link
to the maintainer in your report, with the version, reproduction steps and
approximate time or incident number. It includes starting memory-card saves.

This captures replay data, not MP4/audio files. See the bundled
`docs/DIAGNOSTICS.md` and `START_HERE.txt` for storage details, reporting links,
file contents and replay commands. `replay-diagnostics.py` ships beside the
executable. The earlier SPU corrections and fresh Fit to screen default remain.

# 0.1.10

Correct the SPU noise clock's phase handling when its frequency changes. A
slow-to-fast transition could hold the preceding noise signal for about 424 ms.
The corrected divider and fractional phases match reference PCM across all 64
noise clock controls and dynamic frequency changes, within one rounding unit
after output-gain normalization. Current-build restore and audio-block
partition checks pass. Battle entry and Cloud's attack were exercised with
captured PCM; this does not establish complete audible SFX accuracy.

Fresh settings retain Fit to screen and 4x internal resolution. Existing saved
choices remain authoritative. CD Speed and Fast Loading are excluded.

# 0.1.9

Restore hardware pitch modulation used by the battle-entry sweep and Cloud's
sword attack. The SPU now uses the preceding voice's post-envelope output before
channel volume, applies the full pitch register before saturation, and preserves
sample-position overshoot across ADPCM blocks.

Widescreen defaults to Fit to screen for fresh settings. Existing saved mod and
aspect choices remain authoritative. Internal Resolution still defaults to 4x;
Automatic Disc Switching stays enabled. CD Speed and Fast Loading are excluded.

# 0.1.8

This rollout updates the shared engine to the merged optimization bundle.
Internal Resolution is enabled at 4x by default with saved Native (1x) through
32x choices and the renderer's hardware/memory guards. Disabling it uses native
resolution. CD Speed and Fast Loading packages are excluded.

The existing digital controller, native memory cards and experimental
widescreen feature remain. This build also retains the independently validated
Automatic Disc Switching change from upstream PR #7, enabled by default.
The separate paused expanded-party and character branches are not included.

The maintained release recipe regenerates the resident program from the owned
disc and produces a fresh selective runtime PGO build. The short boot used to
produce profiles is a build step, not new gameplay coverage or a speedup claim.

The Windows release is published through the owner's public fork; upstream
integration remains a pull request. No disc images, private saves or compiler
profiles are included in the archive.

Retain the compiled Vulkan backend option; OpenGL remains the default.
