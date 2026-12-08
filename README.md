# X-Men vs. Street Fighter: Hyper Reborn

A **Clean-Room Native C++20 PC Port & Static Recompilation Engine** for *X-Men vs. Street Fighter* (Capcom CPS-2, Euro `961023`), expanded with **Marvel vs. Capcom 2–style 3v3 teams**, **Street Fighter III: 3rd Strike Parry**, **Training Mode Pro**, **Secret Roster**, **Widescreen & CRT shaders**, and **100% bit-exact GGPO Rollback determinism**.

> **Legal / Clean-Room Notice:** This repository contains **zero** proprietary Capcom ROMs, encryption keys (`.key`), graphics, audio samples, or generated game C++ code (`recomp_out/`). You must supply your own legally owned *X-Men vs. Street Fighter* (`xmvsf` / Euro `961023`) arcade ROM dump to extract assets and generate the local native C++20 build.

---

## Key Features

### Native CPS-2 Recompilation & Hardware Accuracy
- **Static M68k → C++20 Recompiler (`xmvsf_recomp`):** Translates thousands of 68000 functions into native C++20 with hybrid interpreter fallback (`99.9%+` native execution at `59.64 Hz`).
- **Accurate CPS-2 PPU & Raster IRQs:** Scroll 1 (`8×8`), Scroll 2 (`16×16` + rowscroll), Scroll 3 (`32×32`), multi-tile OBJ sprites with hardware priority interleaving, and scanline-accurate Level 4 Raster IRQs.
- **Real Z80 + Capcom QSound DSP Audio:** Full 16-channel QSound PCM/ADPCM spatial audio driven by the native Z80 sound CPU.
- **100% Bit-Exact GGPO Rollback (`cps2_net`):** Deterministic full-machine snapshots (`M68k + HAL + EEPROM + Z80 + QSound + 3v3 + Parry + SecretRoster`), verified under 8-frame rollback well within the `16.77 ms` frame budget.

### Hyper Reborn Gameplay Modes
- **3v3 MvC2 Team Mode (`--3v3`):**
  - 3-pick team selection, 0-frame reserve multiplexing, off-screen recoverable red-HP regen, and 3-member KO auto-promotion.
  - **Signature Assists:** `LK+MK` (Assist 1) and `MK+HK` (Assist 2) using Capcom's verified per-character Variable Counter moves.
  - **Direct Manual Tag-In & Macros:** Quick tap `LB`/`LT` = `3P` Dash / `3K` Super Jump (with 0-frame airborne `LB` Tri-Dash); hold `LB`/`LT` (`≥ 12f`) = Direct Tag-In to `A1`/`A2`.
  - **2- & 3-Character Team Hyper Combo:** Press `LB+LT` with 2 or 3 Super Stocks to unleash synchronized multi-character Hyper Combos (including a virtual 3rd fighter slot with dedicated CRAM palettes and Capcom's 44-frame Super Freeze).
  - **Native 3v3 Arcade HUD:** Renders the 3rd life bar (matching Capcom's slanted parallelogram + gray measurement ruler) and authentic 45° lightning-slash ROM mini-portraits directly into the CPS-2 indexed framebuffer with native OBJ layer priority (fighters and air combos always pass in front of the HUD).
- **SF3: 3rd Strike Parry System:** Tap Forward (High/Mid/Air) or Down (Low) for authentic frame-accurate parries with blue spark VFX, hitstop, and meter gain (`Classic`, `Easy`, or `Off`).
- **Secret Roster:** Access **Zero Chun-Li** (`LEFT` on Akuma) and **Shadow** (`RIGHT` on Akuma, with obsidian silhouette & glowing visor palette overrides) directly on the native character select grid.
- **Training Mode Pro:** Infinite timer & P2 HP refill, live **Hitbox/Hurtbox/Pushbox Viewer**, **Input History**, **Frame Data HUD** (Startup / Active / Frame Advantage), and **P2 Dummy Record & Loop** (`F9` / `F10`).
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
Place your `xmvsf` (Euro `961023`) ROM files + `xmvsf.key` in a local directory (e.g., `./roms/`), then run:
```bash
./build/xmvsf_extract --roms ./roms --out extracted
```

### 4. Generate Native C++20 Recompilation & Rebuild Runtime
```bash
./build/xmvsf_recomp --assets extracted --out recomp_out
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
```

### 5. Run the Game
```bash
# Classic 2v2 Arcade mode
./build/xmvsf_runtime --assets extracted

# Hyper Reborn 3v3 MvC2 mode
./build/xmvsf_runtime --assets extracted --3v3
```

### 6. Run Tests & Rollback Determinism Benchmark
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
| 3P Macro / Hold Tag `A1` | `Q` | `LB` (Tap = `3P`, Hold = Tag `A1`) |
| 3K Macro / Hold Tag `A2` | `E` | `LT` (Tap = `3K`, Hold = Tag `A2`) |
| Assist 1 / Assist 2 (3v3) | `LK+MK` / `MK+HK` | `LK+MK` / `MK+HK` |
| Team Hyper Combo (3v3) | `Q+E` | `LB+LT` (requires 2–3 Super Stocks) |
| Coin / Start | `5` / `1` | `Back` / `Start` |
| Pause & Settings Menu | `TAB` (or hold `1` 3s) | Hold `Start` 3s |

**Display & Debug Hotkeys:** `F3` CRT/Scanlines · `F4` Aspect Ratio · `F8` Texture Filter · `F9` Record P2 Dummy · `F10` Loop P2 Dummy · `F11` / `Alt+Enter` Fullscreen · `F5` SaveState · `F7` LoadState · `F12` Screenshot · `ESC` Quit.
