# Feature Specification: Memory Patch & Debug Toolkit

**Feature Branch**: `013-memory-patch-debug`
**Created**: 2026-12-08
**Status**: Implemented

---

## 1. Overview

Provide a clean-room, deterministic **Memory Patch & Visual Debug Toolkit** for *X-Men vs. Street Fighter: Hyper Reborn* (Capcom CPS-2, Euro `961004`), allowing developers and power users with a legally dumped local ROM to:

1. Declare and toggle safe RAM patches via `extracted/xmvsf_patches.ini`.
2. Watch RAM addresses per frame with change logging (and PC attribution in interpreter mode).
3. Inspect active CPS-2 OBJ sprites (`active_obj_ram()`), draw bounding boxes/indices, and suppress sprites by index on output only.
4. Toggle individual PPU layers (`Scroll 1`, `Scroll 2`, `Scroll 3`, `OBJ`) on output without affecting simulation state, and view `gfx_4bpp` tiles and live CRAM/`live_pal` palettes.
5. Capture screenshots as **PPM + JSON** metadata (frame, sprites, layer toggles, and active patches) reproducible in `xmvsf_diff`.

---

## 2. Functional Requirements

| ID | Requirement | Acceptance Criteria |
| :--- | :--- | :--- |
| **RF-01** | Declarative RAM patches in `extracted/xmvsf_patches.ini` (`address`, `type` `u8`/`u16`/`u32`, `mode`, `value`) | Invalid entries emit readable errors at startup without crashing the runtime |
| **RF-02** | Patch modes `write_once`, `freeze`, and `when` (conditional on another RAM address) | Unit tests in `tests/test_core_hal.cpp` covering every mode against synthetic memory |
| **RF-03** | Patches grouped into `[section]` blocks toggleable in `OverlayMenu` and persisted in `extracted/xmvsf_config.ini` | Enabled/disabled sections persist across restarts |
| **RF-04** | Address watches logging `frame`, `old_value`, and `new_value` | Log written under `extracted/` without mutating simulation state |
| **RF-05** | Record writing M68k `PC` for watched addresses | Supported in interpreter mode; limitation documented for static recompiled mode |
| **RF-06** | Active OBJ sprite listing from `active_obj_ram()` | Entry layout & bank selection verified against `recomp_out/` / `xmvsf_diff` before coding |
| **RF-07** | Colored bounding box + index overlay over each active sprite | Output-only; OBJ RAM untouched |
| **RF-08** | Suppress sprite by index on output (generalizing `ObjSuppressRegion`) | Visual-only; simulation still sees the sprite |
| **RF-09** | Individual output toggles for `Scroll 1`, `Scroll 2`, `Scroll 3`, and `OBJ` | Full-machine CRC-32 identical with layers toggled off |
| **RF-10** | `gfx_4bpp` tile viewer with tile index and selectable palette | Renders decoded 4bpp CPS-2 tiles |
| **RF-11** | Live palette viewer (`live_pal` / CRAM) | Displays colors and subpalette index per page/region |
| **RF-12** | Frame capture as PPM + JSON (frame, sprites, layers, active patches) | JSON contains enough state to reproduce the scene in `xmvsf_diff` |

---

## 3. Non-Functional Requirements & Invariants

- **Clean-Room:** Zero Capcom ROMs, `.key`, `extracted/`, `recomp_out/`, `build/`, or captures tracked in Git.
- **Off by Default:** All patches and debug visualizers start disabled; pure Arcade behavior is preserved identically when off.
- **Visual Indicator:** Display a subtle on-screen badge whenever any memory patch is active.
- **Zero-Warning C++20:** Compiles cleanly under `-Wall -Wextra -Wpedantic -Wconversion -Wsign-conversion`.
- **GGPO Determinism:** Patches are pure functions of frame + config; any simulation-affecting state (e.g., `write_once` applied flags / counters) is stored in a POD `Snapshot` inside `net::FullMachineState` and hashed in `compute_full_state_crc32()`. With patches off, `xmvsf_rollback_bench` must remain 100% bit-exact (`CRC-32 0x1851F2EA`, 8-frame rollback `< 16.77 ms`).
- **Output-Only Cosmetics:** Layer toggles, sprite boxes, index suppression, tile/palette viewers, watches, and PPM+JSON capture must never mutate Work RAM, VRAM, CRAM, or OBJ RAM.
- **Netplay Handshake:** Exchange patch config hash at handshake; abort or disable simulation patches on both peers on mismatch.

---

## 4. `extracted/xmvsf_patches.ini` Grammar (RF-01 / RF-02 / RF-03)

```ini
[infinite_p1_meter]
# address, type (u8|u16|u32), mode (write_once|freeze|when), value [, cond_addr, cond_type, cond_op, cond_val]
patch = 0xFF4214, u8, freeze, 3

[one_shot_flag]
patch = 0xFF5100, u16, write_once, 0x0001
```

- Comments start with `#` or `;`. Blank lines are ignored.
- Sections `[name]` group one or more `patch = ...` lines.
- Valid `type`: `u8`, `u16`, `u32`.
- Valid `mode`: `write_once`, `freeze`, `when` (Phase 2).
- Numbers accept hex (`0x...` / `$...`) or decimal.
- Invalid syntax, unknown type/mode, out-of-range values, or out-of-bounds addresses record a clear line-numbered error string and skip only the offending line without crashing.

---

## 5. Implementation Phases (One Atomic Commit per Phase)

1. **Phase 1 — Patch Parser & Basic Modes (`write_once`, `freeze`):** `include/xmvsf/hal/patch_system.hpp`, `src/hal/patch_system.cpp`, CMake wiring, and unit tests in `tests/test_core_hal.cpp`.
2. **Phase 2 — `when` Conditional Mode, Section Toggles, `OverlayMenu`, INI Persistence & `FullMachineState`:** Conditional evaluation, menu toggles in `extracted/xmvsf_config.ini`, on-screen active-patch badge, deterministic `Snapshot` + config hash for netplay.
3. **Phase 3 — Address Watches & Per-Frame Change Logger:** Watch list parser, per-frame delta log in `extracted/`, and interpreter write-PC hook.
4. **Phase 4 — Output Layer Toggles (`Scroll 1/2/3`, `OBJ`) & PPM+JSON Capture:** PPU output mask (zero simulation impact) + structured metadata capture.
5. **Phase 5 — OBJ Sprite Inspector:** Hardware verification of `active_obj_ram()` & `obj_ram_bank_`, sprite list, colored screen bounding boxes + indices, and output suppression by index.
6. **Phase 6 — Tile (`gfx_4bpp`) & Palette (`live_pal`/CRAM) Viewers.**

---

## 6. Out of Scope

- Arbitrary M68k code injection or runtime modification of `recomp_out/`.
- Distributing ROMs, keys, extracted assets, or pre-made Capcom data patches.
- Tile/sprite editing (inspection and visual suppression only).
- Netplay changes beyond exchanging the patch config hash.
- Non-target ROM revisions (only `xmvsf` Euro `961004`).
