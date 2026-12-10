# Spyro: Year of the Dragon — PS1 Static Recompiler (`v0.1.1-alpha`)

<a href="https://recomplauncher.com"><picture><source media="(prefers-color-scheme: dark)" srcset="https://recomplauncher.com/assets/press/launcher/badge-light.svg"><img alt="Get it on RecompLauncher" src="https://recomplauncher.com/assets/press/launcher/badge-dark.svg" height="48"></picture></a>

A PlayStation 1 static recompiler and native Windows C++20 runtime for **Spyro: Year of the Dragon (NTSC-U Rev 1 / v1.1, `SCUS-94467`)**. No external libraries (Windows SDK + C++20 only).

> **What is in this repository and in the release**
> - **GitHub source:** contains no game code and no game assets. It is the recompiler, the PS1 runtime, the launcher and the QA tools.
> - **Release executable (`spyro3_game.exe`):** includes code that was automatically translated (recompiled) from the game's main program, `SCUS_944.67`. That translated code is Sony/Insomniac's work, not ours.
> - **Your disc:** levels, graphics, music and voices are not in the release. They are read at runtime from your own **Spyro: Year of the Dragon (USA, v1.1 / Rev 1)** `.bin` / `.cue` disc image, which you must supply.

---

## Features (`v0.1.1-alpha`)
- **Portable Windows release** — unzip, point it at your Spyro 3 (USA v1.1) `.bin`/`.cue`, and play. No Visual Studio, no VC++ Redistributable, no extra DLLs.
- **Works with RecompLauncher** — ships with `recomplauncher.json` (copy check for `SCUS-94467`, graphics settings, save and log folders).
- **Desktop launcher (`Spyro3Launcher.exe`)** — drag and drop your `.bin`/`.cue`, verify its SHA-256, pick graphics settings, launch.
- **Direct3D 11 HD mode** — renders the PS1's graphics at a higher resolution; PS1 polygon jitter and texture warping are still present. Optional 16:9 widescreen for 3D gameplay (2D screens such as logos and menus stay 4:3 with black side bars). `F1` switches HD / Classic, `F2` switches 16:9 / 4:3.
- **Classic mode** — the PS1 software renderer at the original resolution.
- **Audio** — 24-voice SPU ADPCM with Gaussian interpolation, SPU reverb, and CD-XA music/voice streaming (44.1 kHz stereo via WinMM).
- **Memory card saves** — DuckStation-compatible 128 KB `.mcr` file (`saves/spyro3_slot1.mcr`).
- **Keyboard and XInput controllers** — analog sticks, rumble, borderless fullscreen (`Alt+Enter` / `F11`).

This is an **alpha**. Automated tests warp into every level, but a full playthrough has not been verified yet. See [PLAYTEST.md](PLAYTEST.md) and press `F12` on anything that looks wrong.

---

## Quick Start (Download & Play)
1. Download **`Spyro3Recomp-v0.1.1-alpha-Windows-x64.zip`** from the [Releases](https://github.com/husainsandouk10-beep/spyro3-recomp/releases) page (or install it inside **RecompLauncher**).
2. Unzip it anywhere and double-click **`Spyro3Launcher.exe`**.
3. Drag and drop your **Spyro: Year of the Dragon (USA, v1.1 / Rev 1)** `.bin` or `.cue` onto the window (or click **Browse ROM...**).
4. Pick your graphics settings and click **PLAY SPYRO 3**.

The zip contains `Spyro3Launcher.exe`, `spyro3_game.exe`, `recomplauncher.json`, this README, `CHANGELOG.md`, `PLAYTEST.md`, `LICENSE` and an empty `rom/` folder. No disc image, no game data.

If the game stops because of an internal error, it shows a message box and writes the reason to `logs/latest_session.log` (a `[FATAL]` line) plus `logs/crash_screen.bmp`. Please attach both to bug reports. Exit codes: 0 normal, 1 disc could not be loaded, 2 internal error, 3 crash.

---

## Controls

| Action | Keyboard | Xbox / PC Controller |
| :--- | :--- | :--- |
| Move | `WASD` or `Arrow Keys` | Left Stick / D-Pad |
| Jump / Confirm (Cross) | `Space` or `Z` | `A` |
| Charge (Square) | `X` or `F` | `X` |
| Flame (Circle) | `C` or `G` | `B` |
| Look / Hover (Triangle) | `V` or `R` | `Y` |
| Camera Left / Right | `Q` / `E` (`1` / `3`) | `LT` / `RT` (`LB` / `RB`) |
| Start / Pause | `Enter` | `Start` |
| Atlas / Guidebook | `Backspace` or `Right Shift` | `Back` / `Select` |
| Toggle HD / Classic PS1 | `F1` | — |
| Toggle 16:9 / 4:3 | `F2` | — |
| Borderless Fullscreen | `Alt+Enter` or `F11` | — |
| Save Bug Screenshot | `F12` (`logs/snap_NNN.bmp`) | — |
| Full 1024×512 VRAM View | `Tab` | — |
| Quit | `Esc` | — |

---

## Building from Source (Developers)
The source repository contains no game code or assets (`generated/` is not committed). Building it produces the translated game code locally from your own disc.
- Requires **Windows 10/11 (x64)** + **Visual Studio 2022** with the **Desktop development with C++** workload:
  ```powershell
  winget install Microsoft.VisualStudio.2022.BuildTools --override "--add Microsoft.VisualStudio.Workload.VCTools --includeRecommended --passive"
  ```
- Clone the repo, double-click **`play.bat`** (or run `.\play.ps1`), pick your Spyro 3 (USA v1.1) `.bin`/`.cue`, and it builds `spyro3_recomp.exe`, recompiles `SCUS_944.67` into `generated/`, and compiles `spyro3_game.exe`. In a source checkout the launcher also shows a **Rebuild** button (hidden in the portable release).
- `spyro3_game.exe` is a windowed (GUI) program, so a terminal does not wait for it. For terminal and QA runs use `build\spyro3_cli.exe` with the same arguments: it runs the game, waits, works with `>` redirection and sets `$LASTEXITCODE`:
  ```powershell
  .\build\spyro3_cli.exe "path\to\Spyro 3.cue" --qa-levels all --qa-atlas --qa-out qa_out > qa_out.txt
  ```

---

## License
Copyright (C) 2026 **HM**. Licensed under **GNU GPL-3.0-or-later** — see [LICENSE](LICENSE).
SPDX-License-Identifier: GPL-3.0-or-later

GPL-3.0 covers HM's original code (recompiler, runtime, launcher); the translated game code in the release binary belongs to Sony/Insomniac and is not covered by the GPL.

Spyro and Spyro: Year of the Dragon are trademarks of their respective owners. This project is not affiliated with or endorsed by Sony Interactive Entertainment, Insomniac Games, Universal Interactive or Activision.
