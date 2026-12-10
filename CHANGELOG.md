# Changelog

## v0.1.1-alpha

### Fixed
- **No more silent exits.** Every internal stop (call limits, loop watchdog, recursion guard, overlay interpreter watchdog, jump to unmapped code, MIPS BREAK / invalid instruction, crashes) now writes a `[FATAL] <reason>` line with PC, RA, the last function and the call stack to `logs/latest_session.log`, saves `logs/crash_screen.bmp`, shows a message box in windowed mode and exits with a non-zero code (2 = internal error, 3 = crash). The last log line always says why the session ended.
- **Slow startup.** The game no longer reads the whole `.bin` (≈650 MB) just to find out it is not an executable; the audio device opens in the background; window messages are handled during startup. The 11-second freeze from one report could not be reproduced; startup now logs `[BOOT]` timings and any frame over 250 ms as `[SLOW]` so a repeat shows up in the log.
- **HD texture seams.** 2D sprites and HUD quads no longer sample texels outside their own image (for example the `1:1|1.30` seam in the Mushroom Speedway timer and the dotted row above the Spyro head).
- **Widescreen 2D screens.** Logos, title, loading screens and the Atlas stay 4:3 with black side bars in 16:9 mode instead of showing 3D in the side bars. 3D gameplay and the pause menu still use the full 16:9 width.
- **Junk at the screen edges on full-screen 2D screens.** The title logos are narrower than the 512-pixel screen, so the 3D demo world showed in a 3–8 pixel strip at the edges. These screens now get a TV-style 8-pixel black edge on each side (gameplay is not cut). The display is also cropped to the range the game sets with GP1(06h)/GP1(07h); Spyro 3 always sets the full 512×240, so that crop changes nothing for this game.
- **Spyro3Launcher** reports when the game exits with an error instead of always saying it closed cleanly.
- A disc path that fails to load is no longer saved to `config.ini` (it used to replace the last good path).
- The session log of the previous run is kept as `logs/previous_session.log`, and `F12` screenshot numbers continue across runs instead of overwriting `snap_001.bmp`.

### Changed
- `spyro3_game.exe` is now a Windows GUI program: no console window when started from Explorer, Spyro3Launcher or RecompLauncher. Started from a terminal it prints to that terminal; pipe it (`| Out-Host`) to make the shell wait.
- Disc errors (no disc, wrong disc) are shown in a message box when there is no console.
- The SHA-256 disc check is built into `Spyro3Launcher.exe`; `spyro3_recomp.exe` is no longer in the release zip.
- The launcher's **Rebuild** button only appears in a source checkout.
- New `[PROGRESS] level A -> B | total gems=G eggs=E` log line at every level change, with a `[WARN]` line if the gem or egg total goes down.
- `PLAYTEST.md`: checklist for a full playthrough (every homeworld, minigame type and boss, save / quit / reload, what to report).
- QA (`--qa-levels`): before testing movement, pause and the Atlas, the runner waits until the player has control (skipping dialogue and cutscenes) and retries a test that had no effect, so homeworlds with opening dialogue (20, 30, 40, 46, ...) are now actually tested. New `--qa-dump-ram`. Source builds also get `build\spyro3_cli.exe`, a console front end that runs `spyro3_game.exe` with the same arguments and waits for it (works with `>` redirection and `$LASTEXITCODE`); it is not in the release zip.
- README, LICENSE and the RecompLauncher text now say plainly what the release contains: the source repository has no game code or assets; `spyro3_game.exe` contains code automatically translated from `SCUS_944.67`; levels, graphics, music and voices are read from the player's own disc. HD mode renders at a higher resolution but PS1 polygon jitter and texture warping are still present.

### Known issues
- About 5% of function calls during play still run through the interpreter (Agent 9's Lab about 12%).
- A full playthrough has not been verified yet; see `PLAYTEST.md`.

## v0.1.0-alpha
- First public alpha.
