# Feature Specification: Native 3v3 Arcade HUD (3 Life Bars + Portraits)

**Feature Branch**: `012-native-3v3-hud`
**Created**: 2026-12-07
**Status**: Implemented

## Overview

In 3v3 MvC2 mode, X-Men vs. Street Fighter's native CPS-2 HUD only displays 2 life bars (Point + Partner 1) and 1 portrait (Point). Previously, a software overlay box covered the native Partner bar with code-drawn rectangles (`A1`/`A2`), which clashed with Capcom's pixel-art HUD.

This feature renders **all 3 team members' life bars and authentic character portraits** using Capcom's **own decoded CPS-2 ROM tiles (`gfx_4bpp`) and character palettes (`kRomTblPalettes`)** directly inside the native indexed framebuffer (`fb`) + unused high LUT slots (`live_pal[240..247]`), so the 3rd bar and reserve mini-portraits pass through the exact same OpenGL CRT/Scanlines/Bilinear shader pipeline as the rest of the game — 100% Clean-Room, zero external sprite editing, zero CRAM collision, and zero impact on `FullMachineState` / GGPO rollback determinism.

## ROM-Verified Hardware Mapping (XMVSF Euro 961004)

- **Battle HUD OBJ buffer:** `0x924000` (copied to OBJ RAM when `0xFFFA9C != 0`, verified at `01DBDE`).
- **Battle HUD Portrait Table:** `0x0073F6` (`sub_00532C` in `recomp_part_01.cpp`), indexed by `char_id2 << 3`. Each fighter has 3 columns × 2 rows (48×32 px) of 16×16 OBJ tiles at `0x15400 + read16(0x0073F6 + (char_id2 << 3) + col*2)` (+`0x10` for row 1). Covers all 19 characters including Zero Chun-Li (`0x24`).
- **Portrait Palettes:** Uses each fighter's own `Pal 0` (body palette) from `kRomTblPalettes` (`0x1145A8 + char_id2 * 2 + (alt_color ? 0x60 : 0)`), loaded into unused host LUT slots `live_pal[240..245]` (outside CPS-2 CRAM `0..127`).
- **Partner Life Bar:** Native Partner bar sits at `y = 28..35` (`0x9240E0` P1 / `0x924220` P2). Bar #3 (`A2`) clones the exact native bar bevel/frame 10 px below (`y = 38..45`) and fills with Capcom's exact live green/red HP colors scaled to `A2`'s `green_hp` and `red_hp`.

## Requirements

1. **Authentic Native 3-Bar Layout:**
   - Bar #1 (Point): 100% untouched Capcom native HUD.
   - Bar #2 (`A1`): Capcom native Partner bar + authentic downsampled mini-portrait of `A1` (`18×12`) on the outer edge.
   - Bar #3 (`A2`): Native-styled 3rd life bar immediately below Bar #2 + authentic downsampled mini-portrait of `A2` (`18×12`), displaying live `green_hp` and recoverable `red_hp` (mirrored right-to-left for P1, left-to-right for P2).
2. **State Feedback:**
   - KO'd reserves display a desaturated/dimmed mini-portrait and empty bar.
   - Active Assist highlights its mini-portrait border in cyan; Hold-Tag highlights in gold.
   - Automatically hidden whenever `mode != Mvc2_3v3`, outside live battle (`in_battle == 0`), or when Capcom hides the HUD (`0xFFFA9C == 0` during Super Flashes/intros).
3. **Zero CRAM / Rollback Impact:**
   - Uses only host-side `live_pal[240..247]` and post-render `fb` compositing.
   - Does NOT modify `FullMachineState`, VRAM, or CRAM; GGPO rollback CRC remains 100% bit-exact.
4. **Widescreen & Aspect Support:**
   - Anchors horizontally around `ox = (width - 384) / 2` so `384×224` and `480×224` widescreen align cleanly with Capcom's native HUD.

## 3v3 VS / Loading Screen Extension

In **3v3 MvC2 mode**, the VS / Loading screen (`game_mode == 0x0004`, `sub_phase == 2`, `loop_phase != 0`, non-boss) displays **all 3 fighters per team** using Capcom's official multi-palette VS illustrations directly from ROM:

- **VS Portrait Table:** `0x000F9DE6 + char_id * 2` (`0x00..0x24`, all 19 fighters) → compressed CPS-2 tile list (`0x002A6872..0x002A744A`) with per-tile `pal_offset (0..4)`.
- **VS Multi-Palette Banks (5 palettes / 160 bytes per fighter):** `0x0011A27C + char_id * 0x50` (P1) and `0x0011AE9C + char_id * 0x50` (P2 alt), plus Shadow tinting when `is_shadow != 0`.
- **Clean Z-Order:** PPU suppresses only the native 2v2 portraits (`pal 4..21`) and 2v2 names (`pal 1`) via `ObjSuppressRegion` sentinel `0xFD`, preserving Capcom's animated golden sunrays (`Scroll2`/`Scroll3`) behind and the native **`VS` logo (`pal 24`)** in front of all 6 portraits.
- **Deterministic Animation & Boss Safety:** Staggered 14-frame slide-in driven by `Mvc2TeamSystem::Snapshot::vs_screen_frames` (in `FullMachineState`); Apocalypse (`0x10`) and 2v2 Arcade mode remain 100% native Capcom.
