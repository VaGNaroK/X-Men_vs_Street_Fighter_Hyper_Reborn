# X-Men vs. Street Fighter: Hyper Reborn `v0.3.0-beta.2`

[🇧🇷 Português](README.md) | **🇺🇸 English**

> **Beta Status (`v0.3.0-beta.2`):** This project has reached **Beta** — fully playable end-to-end with **Deterministic Replays + Replay Takeover + TAS Studio**, **Training Mode 2.0**, **GGPO Online + Quick Chat + Spectator Mode**, and full **3v3 MvC2**! Use the **"Reportar Bug (GitHub)"** button inside the Launcher (or open a [GitHub Issue](https://github.com/VaGNaroK/X-Men_vs_Street_Fighter_Hyper_Reborn/issues)) to share feedback.

A **Clean-Room Native C++20 PC Port & Static Recompilation Engine** for *X-Men vs. Street Fighter* (Capcom CPS-2, Euro `961004`), expanded with **Marvel vs. Capcom 2–style 3v3 teams**, **Universal Air Dash**, **Street Fighter III: 3rd Strike Parry**, **Training Mode Pro**, **Secret Roster**, **Widescreen & CRT shaders**, **Visual Debug Toolkit**, **Clean-Room GUI Launcher**, and **100% bit-exact GGPO Rollback determinism**.

> **Legal / Clean-Room Notice:** This repository contains **zero** proprietary Capcom ROMs, encryption keys (`.key`), graphics, audio samples, or generated game C++ code (`recomp_out/`). You must supply your own legally owned *X-Men vs. Street Fighter* (`xmvsf` / Euro `961004`) arcade ROM dump to extract assets and play.

---

## Key Features

### Native CPS-2 Recompilation & Hardware Accuracy
- **Static M68k → C++20 Recompiler (`xmvsf_recomp`):** Translates thousands of 68000 functions into native C++20 with hybrid interpreter fallback (`99.9%+` native execution at `59.64 Hz`).
- **Accurate CPS-2 PPU & Raster IRQs:** Scroll 1 (`8×8`), Scroll 2 (`16×16` + rowscroll), Scroll 3 (`32×32`), multi-tile OBJ sprites with hardware priority interleaving, and scanline-accurate Level 4 Raster IRQs.
- **Real Z80 + Capcom QSound DSP Audio:** Full 16-channel QSound PCM/ADPCM spatial audio driven by the native Z80 sound CPU.
- **100% Bit-Exact GGPO Rollback (`cps2_net`):** Deterministic full-machine snapshots (`M68k + HAL + EEPROM + Z80 + QSound + 3v3 + Parry + SecretRoster + AirDash`), verified under 8-frame rollback well within the `16.77 ms` frame budget.

### Hyper Reborn Gameplay Modes
- **3v3 MvC2 Team Mode (`--3v3`):**
  - 3-pick team selection, 0-frame reserve multiplexing, off-screen recoverable red-HP regen, and 3-member KO auto-promotion.
  - **Signature Assists:** `LK+MK` (Assist 1) and `MK+HK` (Assist 2) using Capcom's verified per-character Variable Counter moves.
  - **Direct Manual Tag-In & Macros:** Quick tap `LB`/`LT` = `3P` Dash / `3K` Super Jump (with 0-frame airborne `LB` Tri-Dash); hold `LB`/`LT` (`≥ 12f`) = Direct Tag-In to `A1`/`A2`.
  - **2- & 3-Character Team Hyper Combo:** Press `LB+LT` with 2 or 3 Super Stocks to unleash synchronized multi-character Hyper Combos with a **3-in-1 diagonal comic-book Super Flash Cut-In** inside Capcom's single `64px` orange bar.
  - **Native 3v3 Arcade HUD & Character Select:** Renders the 3rd life bar (matching Capcom's slanted parallelogram + segmented gray KO/empty track), the 2nd lightning-slash portrait aligned directly beside Assist 2's bar with native OBJ priority, **all 3 standing fighters simultaneously** on Character Select, and live 3-slot team cards at the top.
- **Universal Air Dash (`8-Way MvC2`, `--air-dash 8way|off`):** Optional 8-directional Magneto/Storm-style air dash for fighters without a native air dash (`PP + dir` or `LB + dir` with punch suppression), featuring immediate air-normal cancel into aerial combos, anti-phase aerial pushbox, and trailing wind-line VFX. Defaults to `8-Way MvC2`; for pure Arcade use `--air-dash off`. Storm, Magneto, Chun-Li, and Zero Chun-Li remain 100% untouched; Rogue keeps her native forward air dash and gains universal back/diagonal air dashes; M. Bison receives the full 8-Way Universal Air Dash.
- **Clean-Room Stage Select (`Spec 024`):** Pick any of the **11 native CPS-2 stages** (`00: APOCALYPSE` through `10: MALL MAYHEM`) or `AUTO (ARCADE)` from the Pause Menu (`STAGE SELECT`, persisted in `xmvsf_config.ini`).
- **6-Button Custom Character Colors (`Spec 023`):** **6 independent palettes per fighter** (`LP`, `MP`, `HP` Brown, `LK` Noir, `MK` Violet, `HK` Silver) with live `LB`/`LT` preview on Character Select, keeping 100% of original Capcom skin, eyes, and outlines untouched.
- **SF3: 3rd Strike Parry System:** Tap Forward (High/Mid/Air) or Down (Low) for authentic frame-accurate parries with blue spark VFX, hitstop, and meter gain (`Classic`, `Easy`, or `Off`).
- **Secret Roster:** Access **Zero Chun-Li** (`LEFT` on Akuma) and **Shadow** (`RIGHT` on Akuma, with obsidian silhouette & glowing visor palette overrides) directly on the native character select grid.
- **Training Mode 2.0 (Fighting Game Lab — `Spec 026`):** Infinite timer, **Quick Position Reset** (`Coin`/`Backspace` for Center/Left/Right Corner), **Auto-Block** (`OFF` / `ALWAYS` / `AFTER 1ST`), **3-Slot Random Mix-Up Dummy** (`F9` / `Shift+F9` / `F10`), live **Hitbox/Hurtbox/Pushbox Viewer**, **Input History**, and **Frame Data HUD** in official Arcade Typography (Spec 022).
- **Deterministic Replays (`.xvsrep`), Replay Takeover & TAS Studio (`Spec 025`):** Auto-recording for Online and Arcade/VS matches (50-file rotation), SF6-style **Replay Takeover** (`F1`/`F2` to take control of P1/P2, `Backspace` instant retry), and BizHawk-style **TAS Studio** (`R` rerecord, `.` frame step, `0.25x..4x`, 4 timeline SaveState slots, `tas_*.xvsrep` export).
- **GGPO Rollback Online + `F1` Lobby + Spectator Mode (`Spec 027`):** Arcade *"Here Comes a New Challenger!"* alerts, discreet connection signal indicator on the scoreboard, controller-friendly Quick Chat in the `F1` Lobby, and **Spectator Mode** (both Frame-0 and mid-match join via zero-RLE chunked snapshots).
- **Clean-Room GUI Launcher (`./xmvsf-launcher`, `Spec 029`):** Modern **CustomTkinter** launcher (Tkinter fallback) with isolated ROM prep, **Replays / TAS** browser, **automatic GitHub Release update checker**, **Clean-Room `.zip` Backup/Restore**, **desktop shortcut + official icon**, and sanitized bug reports.
- **Memory Patch & Visual Debug Toolkit:** Declarative RAM patches (`extracted/xmvsf_patches.ini`), address watches, PPU layer toggles (`Shift+1..4`), OBJ sprite inspector (`Shift+5`, `Shift+0`), `gfx_4bpp` tile viewer (`Shift+6`), live CRAM palette viewer (`Shift+7`), and paired PPM+JSON frame captures (`F12`).
- **Modern Frontend & Quality of Life:**
  - SDL2 + OpenGL 3.3 renderer with **CRT / Scanlines**, **Nearest / Bilinear / Sharp Bilinear** filtering, and **4:3 / Native / Stretch / Widescreen (`480×224`)** aspect options.
  - **6-Language Pause & Quick Settings Menu** (`EN`, `PT`, `ES`, `FR`, `DE`, `IT`) with interactive **P1/P2 Button Config** and automatic INI persistence (`extracted/xmvsf_config.ini`).

---

## Specifications (Spec-Driven Development)

All major systems are documented under [`specs/`](specs/):

| Spec | Module |
| :--- | :--- |
| `001-core-cps2-port` | CPS-2 decryption, GFX planar decode, M68k recompiler, PPU, Z80/QSound, SDL2+GL3 runtime |
| `002-pause-menu-and-config` | Pause menu, 6-language UI localization, INI config persistence |
| `003-secret-roster` | Native select-screen slots & battle palette overrides for Shadow & Zero Chun-Li |
| `004-sf3-parry` | Street Fighter III: 3rd Strike Parry mechanics, hitstop, and camera-projected ring VFX |
| `005-udp-rollback-netplay` | Deterministic `FullMachineState` snapshots, CRC-32 verification, GGPO rollback manager |
| `006-training-mode` | Training Mode core (infinite timer, P2 HP refill, meter refill) |
| `007-mvc2-3v3-assists` | 3v3 team multiplexer, 3-pick select, assists, direct hold-tag, 3-member KO promotion |
| `008-mvc2-team-hyper-combo` | 2- & 3-character simultaneous Team Hyper Combos + virtual 3rd fighter slot |
| `009-machine-trace` | Deterministic binary machine telemetry & trace viewer (`xmvsf_trace_view`) |
| `010-button-config-menu` | Interactive keyboard & USB gamepad remapping menu |
| `011-training-mode-pro` | Hitbox viewer, input history, frame data HUD, P2 dummy record/playback |
| `012-native-3v3-hud` | Native CPS-2 framebuffer 3rd life bar & 45° lightning-slash ROM mini-portraits |
| `013-memory-patch-debug` | Declarative RAM patches, watches, PPU layer toggles, OBJ inspector, tile/palette viewers & PPM+JSON capture |
| `014-universal-air-dash` | Optional Universal Air Dash (`8-Way MvC2`), Magneto/Storm-style air-normal cancel, aerial pushbox, native exclusion list & GGPO snapshot |
| `015-user-launcher` | Clean-Room CustomTkinter GUI Launcher + Linux `.AppImage` & Windows Portable `.exe` packaging |
| `023-custom-character-colors` | 6-Button Custom Character Colors (LP..HK) with hardware-verified clothing masks & live `LB`/`LT` preview |
| `024-stage-select` | Clean-Room Stage Select for all 11 native stages (`0x00FF5113`) via Pause Menu & `xmvsf_config.ini` |

---

## Building & Running (Linux)

### 1. Dependencies
- C++20 compiler (`g++` 12+ or `clang++` 15+)
- `cmake` (≥ 3.20), `ninja-build` (or `make`), `pkg-config`
- `SDL2` development libraries (`libsdl2-dev`) and OpenGL (`libgl-dev`)

### 2. Configure & Build Tools
```bash
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
```

### 3. Extract Your Legally Owned ROM Assets
Place your `xmvsf` (Euro `961004`) ROM files + `xmvsf.key` in a local directory (e.g., `./roms/`), then run:
```bash
./build/xmvsf_extract --rom-dir ./roms --out-dir extracted
```

### 4. Generate Native C++20 Recompilation & Rebuild Runtime
```bash
./build/xmvsf_recomp --assets extracted --out-dir recomp_out
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
```

### 5. Run the Game (CLI or GUI Launcher)
```bash
# Modern CustomTkinter GUI Launcher (recommended for testers!)
./xmvsf-launcher

# Or run directly via CLI:
./build/xmvsf_runtime --assets extracted --3v3 --air-dash 8way
```

### 6. Build Clean-Room Portable Distributions (Alpha Releases)
Portable builds compile with `-DXMVSF_ENABLE_RECOMP=OFF` and contain **zero** Capcom ROMs, keys, or generated C++:
```bash
# Linux x86_64 AppImage -> dist/XMVSF-Hyper-Reborn-v0.2.0-alpha.18-x86_64.AppImage
./packaging/build_appimage.sh
```
```powershell
# Windows x64 Portable (.exe) -> dist\XMVSF-Hyper-Reborn-v0.2.0-alpha.18-win64-portable.zip
.\packaging\build_windows_portable.ps1
```
Automated **GitHub Actions** builds for both **Linux `.AppImage`** and **Windows Portable `.exe`** are configured in [`.github/workflows/release.yml`](.github/workflows/release.yml).

### 7. Run Tests & Rollback Determinism Benchmark
```bash
ctest --test-dir build --output-on-failure
./build/xmvsf_rollback_bench --assets extracted
```

---

## Controls & Hotkeys

| Action | P1 Keyboard | USB Gamepad (XInput / X360) |
| :--- | :--- | :--- |
| Movement | `W` `A` `S` `D` | D-Pad / Left Stick |
| Punches (`LP` / `MP` / `HP`) | `J` / `K` / `L` | `X` / `Y` / `RB` |
| Kicks (`LK` / `MK` / `HK`) | `U` / `I` / `O` | `A` / `B` / `RT` |
| 3P Macro / Hold Tag `A1` | `Q` | `LB` (Tap = `3P` / Air Dash, Hold = Tag `A1`) |
| 3K Macro / Hold Tag `A2` | `E` | `LT` (Tap = `3K`, Hold = Tag `A2`) |
| Assist 1 / Assist 2 (3v3) | `LK+MK` / `MK+HK` | `LK+MK` / `MK+HK` |
| Team Hyper Combo (3v3) | `Q+E` | `LB+LT` (requires 2–3 Super Stocks) |
| Coin / Start | `5` / `1` | `Back` / `Start` |
| Pause & Settings Menu | `TAB` (or hold `1` 3s) | Hold `Start` 3s |

**Display & Debug Hotkeys:** `F3` CRT/Scanlines · `F4` Aspect Ratio · `F8` Texture Filter · `F9` Record P2 Dummy · `F10` Loop P2 Dummy · `F11` / `Alt+Enter` Fullscreen · `F5` SaveState · `F7` LoadState · `F12` Screenshot (PPM+JSON) · `Shift+1..7` Debug Views · `ESC` Quit.
