# Final Fantasy VII v@VERSION@-speedrun for Windows

## Start a live run

Extract this edition into its own writable folder. Open Final_Fantasy_7.exe.
Choose your original US game discs. For a full game, configure all three
in order and start on Disc 1. Automatic disc switching is enabled.
Use the keyboard or a gamepad for Player 1. Choose Play.

The New Game / Continue screen shows v@VERSION@-speedrun above psxrecomp
in the upper right. Play at normal speed in
4:3. Mods offers Internal Resolution and Interpolated FPS. Both default off.
The latter blends frames on OpenGL, which can soften motion and delay the
picture by one refresh. It does not change game or input timing.
The game uses normal dialogue, loading and memory card timing.
Save and load through the game's own menus.
Fast-forward, rewind, save states, manual disc changes and external mods
are unavailable. Recording is always on.

## Keep the recording

Every live launch gets a fresh folder under saves/diagnostics, named
run-YYYYMMDD-HHMMSSZ using UTC. A number distinguishes launches in the same
second. Keep enough free space for a growing log. Quit normally at the end
to finish run-@VERSION@-speedrun.psxrpl. A crash or forced quit may leave
an incomplete recording. The current limit is 5,184,000 guest frames,
about 24 hours. Check for the replay file before sharing.

The .psxrpl file contains the starting cards and controller input.
The session folder also includes settings, starting saves, inputs.csv,
movement.csv, telemetry.csv and session.json with the version, source
revision and executable identity. These files can reveal saved progress,
names and local settings. Share only with people you trust.

## Watch a run

1. Use the exact speedrun executable that made the file. Configure the same
   discs, starting on the recorded disc. A reviewer supplies their own discs.
2. In the launcher, open Player 1's input source list, choose Replay file
   and select the .psxrpl file. Tick Show inputs to see Player 1 buttons and
   frame numbers during playback. Choose Play. To cancel before playing, reopen
   the list and choose Return to live input.
3. Playback controls Player 1 automatically and uses temporary cards. Live
   controller input cannot take over. The screen identifies playback.
   The player exits at the end. Find the result in the new review-... folder
   under saves/diagnostics, in verdict.json. Check the frame counts and
   synchronization result. Treat missing, incomplete or divergent playback
   as unverified. A difference marked only "av" can occur with different
   graphics settings even when the game state matches. Launch again for live input.

## Review movement

Match movement.csv to inputs.csv by sequence. In field mode, step_id and
fraction track the field encounter counters. Filter step_advanced to 1 for
observed advances of two within the same field, including wraparound.
cross_up_vblanks counts consecutive guest refreshes without Cross up to
each sample, restarting when the field changes or Cross is pressed. It
includes stationary time. Use fraction and the individual input rows to
distinguish movement from standing still. Cross is the default Cancel
button. Check any remapping before interpreting it as Cancel.

A replay re-executes gameplay. It contains no video or audio recording.
A matching replay checks reproducibility. It cannot prove who played,
whether the inputs were edited or whether a leaderboard accepts the run.
