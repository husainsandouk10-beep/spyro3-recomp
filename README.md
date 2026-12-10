# Spyro: Year of the Dragon — PS1 Static Recompiler (`v0.1.0-alpha`)

A ground-up PlayStation 1 static recompiler and native Windows C++20 runtime for **Spyro: Year of the Dragon (NTSC-U Rev 1 / v1.1, `SCUS_944.67`)**, built with **zero external library dependencies** (pure Windows 11 SDK + MSVC + CMake + Ninja).

> **Legal Notice:** This repository and its releases contain **zero** Sony, Insomniac Games, or Universal copyrighted game code, art, music, or voice assets. You must supply your own legally dumped **Spyro: Year of the Dragon (USA, v1.1 / Rev 1)** `.bin` / `.cue` disc image.

---

## Features (`v0.1.0-alpha`)
- **Native Desktop Launcher (`Spyro3Launcher.exe`)** — drag & drop your `.bin`/`.cue`, verify SHA-256, pick graphics settings, build automatically, and launch in one click.
- **Static MIPS R3000A → C++20 Recompiler** (`spyro3_recomp`) that extracts and compiles `SCUS_944.67` straight from your disc image into native x64 code.
- **Direct3D 11 HD Hardware Renderer + True 16:9 Widescreen** — renders 3D scenes at native window / fullscreen resolution with automatic dedicated-GPU selection and live `F1` (HD / Classic PS1) and `F2` (16:9 / 4:3) toggling.
- **Full PS1 Audio Pipeline** — 24-voice SPU ADPCM with 4-point Gaussian interpolation, hardware SPU reverb, and CD-XA music/voice streaming with a 16-tap polyphase Sinc FIR filter via WinMM (44.1 kHz stereo).
- **128 KB PS1 Memory Card Saving** — standard DuckStation-compatible `.mcr` save file (`saves/spyro3_slot1.mcr`).
- **Keyboard & XInput Controller Support** — DualShock analog + vibration/rumble support and borderless fullscreen (`Alt+Enter` / `F11`).

---

## Quick Start (Windows)

### Prerequisites
- **Windows 10 / 11 (x64)**
- **Visual Studio 2022** with the **Desktop development with C++** workload (or Visual Studio 2022 Build Tools):
  ```powershell
  winget install Microsoft.VisualStudio.2022.BuildTools --override "--add Microsoft.VisualStudio.Workload.VCTools --includeRecommended --passive"
  ```
- Your own legal dump of **Spyro: Year of the Dragon (USA, v1.1 / Rev 1)** (`.bin` or `.cue`).

### Open & Play with `Spyro3Launcher.exe`
1. **If you downloaded a GitHub Release zip:** double-click **`Spyro3Launcher.exe`** directly!
   *(If you cloned the source from GitHub: double-click `play.bat` once to compile `Spyro3Launcher.exe`, then open `Spyro3Launcher.exe` anytime.)*
2. **Drag & drop** your Spyro 3 (USA, v1.1 / Rev 1) `.bin` or `.cue` onto the launcher window — or click **Browse ROM...** (or place it inside `rom/`).
3. Choose your preferred **Renderer (HD / Classic)**, **Aspect Ratio (16:9 / 4:3)**, and **Windowed / Fullscreen** mode.
4. Click **BUILD & PLAY** — on the first run it verifies your ROM, recompiles `SCUS_944.67` to C++20, compiles `build/spyro3_game.exe`, and launches Spyro 3!
5. Every time after the first build, `Spyro3Launcher.exe` shows **PLAY SPYRO 3** and launches immediately.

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

## License
Copyright (C) 2026 **HM**. Licensed under **GNU GPL-3.0-or-later** — see [LICENSE](LICENSE).
