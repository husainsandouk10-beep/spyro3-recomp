# Spyro: Year of the Dragon — PS1 Static Recompiler (`v0.1.0-alpha`)

<a href="https://recomplauncher.com"><picture><source media="(prefers-color-scheme: dark)" srcset="https://recomplauncher.com/assets/press/launcher/badge-light.svg"><img alt="Get it on RecompLauncher" src="https://recomplauncher.com/assets/press/launcher/badge-dark.svg" height="48"></picture></a>

A ground-up PlayStation 1 static recompiler and native Windows C++20 runtime for **Spyro: Year of the Dragon (NTSC-U Rev 1 / v1.1, `SCUS-94467`)**, built with **zero external library dependencies** (pure Windows 11 SDK + C++20).

> **Legal Notice:** This repository and its releases contain **zero** Sony, Insomniac Games, or Universal copyrighted game assets (no levels, models, textures, music, voices, or ROMs). You must supply your own legally dumped **Spyro: Year of the Dragon (USA, v1.1 / Rev 1)** `.bin` / `.cue` disc image to play.

---

## Features (`v0.1.0-alpha`)
- **Zero-Dependency Portable Windows Release** — unzip, drop in your Spyro 3 (USA v1.1) `.bin`/`.cue`, and click **Play** (no Visual Studio, no VC++ Redistributable, and no external DLLs required).
- **Works with RecompLauncher** — ships with `recomplauncher.json` for Easy Setup, Verified Copies (`SCUS-94467`), in-launcher graphics settings, Big Picture mode, and automatic save backups.
- **Native Desktop Launcher (`Spyro3Launcher.exe`)** — drag & drop your `.bin`/`.cue`, verify SHA-256, pick graphics settings, and launch in one click.
- **Direct3D 11 HD Hardware Renderer + True 16:9 Widescreen** — renders 3D scenes at native window / fullscreen resolution with automatic dedicated-GPU selection and live `F1` (HD / Classic PS1) and `F2` (16:9 / 4:3) toggling.
- **Full PS1 Audio Pipeline** — 24-voice SPU ADPCM with 4-point Gaussian interpolation, hardware SPU reverb, and CD-XA music/voice streaming with a 16-tap polyphase Sinc FIR filter via WinMM (44.1 kHz stereo).
- **128 KB PS1 Memory Card Saving** — standard DuckStation-compatible `.mcr` save file (`saves/spyro3_slot1.mcr`).
- **Keyboard & XInput Controller Support** — DualShock analog + vibration/rumble support and borderless fullscreen (`Alt+Enter` / `F11`).

---

## Quick Start (Download & Play)
1. Download **`Spyro3Recomp-v0.1.0-alpha-Windows-x64.zip`** from the [Releases](https://github.com/husainsandouk10-beep/spyro3-recomp/releases) page (or install directly inside **RecompLauncher**).
2. Unzip it anywhere and double-click **`Spyro3Launcher.exe`**.
3. **Drag & drop** your legally dumped **Spyro: Year of the Dragon (USA, v1.1 / Rev 1)** `.bin` or `.cue` onto the window (or click **Browse ROM...**).
4. Pick your graphics settings and click **PLAY SPYRO 3**!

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
| Save HD Bug Screenshot | `F12` (`logs/snap_NNN.bmp`) | — |
| Full 1024×512 VRAM View | `Tab` | — |
| Quit | `Esc` | — |

---

## Building from Source (Developers)
The GitHub source repository is 100% clean-room (contains no `generated/` files).
- Requires **Windows 10/11 (x64)** + **Visual Studio 2022** with the **Desktop development with C++** workload:
  ```powershell
  winget install Microsoft.VisualStudio.2022.BuildTools --override "--add Microsoft.VisualStudio.Workload.VCTools --includeRecommended --passive"
  ```
- Clone the repo, double-click **`play.bat`** (or run `.\play.ps1`), pick your Spyro 3 (USA v1.1) `.bin`/`.cue`, and it automatically builds `spyro3_recomp.exe`, recompiles `SCUS_944.67` to `generated/`, and compiles `spyro3_game.exe`.

---

## License
Copyright (C) 2026 **HM**. Licensed under **GNU GPL-3.0-or-later** — see [LICENSE](LICENSE).
