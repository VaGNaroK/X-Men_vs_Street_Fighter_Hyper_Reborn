# Spec 024 — Clean-Room Stage Select (`0x00FF5113`)

**Status:** Implemented (`v0.2.0-alpha.11+`)
**Target ROM:** X-Men vs. Street Fighter (Euro `961004`, CPS-2)
**Scope:** Pause Menu (`OverlayMenu`), `xmvsf_config.ini`, Runtime Frame Loop (`src/runtime/main.cpp`), GGPO Rollback Determinism

---

## 1. Overview

Capcom's original arcade *X-Men vs. Street Fighter* selects stages automatically (sequentially in Arcade Mode or via the 32-entry table at `0x088BFA` in Versus Mode) with no user-facing Stage Select screen.

This specification adds a **100% Clean-Room Native Stage Select** accessible from the Pause Menu (`TAB` / hold `START` 2s) and persisted in `xmvsf_config.ini`, allowing players to either keep classic Arcade progression (`AUTO`) or lock any of the **11 native CPS-2 stages (`0x00..0x0A`)** across Arcade, Versus, Training, 2v2, and 3v3 modes.

---

## 2. Hardware-Verified Memory & ROM Layout (Euro `961004`)

Verified directly against the statically recompiled M68k code (`recomp_out/`) and ROM data (`extracted/rom_data.bin`):

| Symbol / Address | Type | Verified Role |
|---|---|---|
| `0x00FF5113` (`-$2EED(A5)`) | `u8` | Authoritative Capcom Stage ID (`0x00..0x0A`). Clamped via `CMPI.B #$A, -$2EED(A5); BLS` at `00A7CE` (`recomp_part_05.cpp`). |
| `0x00FF5104` (`-$2EFC(A5)`) | `u16` | Game Mode (`0x0000` = Title/Attract, `0x0004` = Character Select, `0x0008` = Active Battle). |
| `0x0000BABC` / `0x0000BAE6` | M68k | Capcom's VS/Transition stage picker (`0x088BFA` table contains `0x01..0x0A`). |
| `0x0006FFEA` .. `0x0007019C` | M68k | Native stage loader: reads `0x00FF5113` to initialize Scroll 1/2/3 tilemaps, CRAM palettes, parallax limits (`0x0707E6`), ground height, raster IRQs, and QSound BGM. |
| `0x00004C1C` | ROM | Official 16-bit relative offset table for all 11 Capcom stage names (`0x00..0x0A`). |

### Complete Verified Stage ID Table (`0x00..0x0A`)

| Stage ID | ROM Name (`0x004C1C`) | Pause Menu Display |
|---:|---|---|
| `-1` | *(Default)* | `< AUTO (ARCADE) >` |
| `0` (`0x00`) | `APOCALYPSE NOW!` | `< 00: APOCALYPSE >` |
| `1` (`0x01`) | `SHOWDOWN IN THE PARK` | `< 01: SHOWDOWN >` |
| `2` (`0x02`) | `DEATH VALLEY` | `< 02: DEATH VALLEY >` |
| `3` (`0x03`) | `THE CATARACT` | `< 03: THE CATARACT >` |
| `4` (`0x04`) | `THE TEMPLE OF FISTS` | `< 04: TEMPLE FISTS >` |
| `5` (`0x05`) | `ON THE HILLTOP` | `< 05: HILLTOP >` |
| `6` (`0x06`) | `MANHATTAN` | `< 06: MANHATTAN >` |
| `7` (`0x07`) | `RAGING INFERNO` | `< 07: INFERNO >` |
| `8` (`0x08`) | `CODE RED` | `< 08: CODE RED >` |
| `9` (`0x09`) | `DEAD OR LIVE: THE SHOW` | `< 09: DEAD OR LIVE >` |
| `10` (`0x0A`) | `MALL MAYHEM` | `< 10: MALL MAYHEM >` |

---

## 3. Clean-Room Runtime Integration

1. **Configuration (`include/xmvsf/hal/overlay_menu.hpp`, `src/hal/overlay_menu.cpp`):**
   - `RuntimeConfig::stage_select` (`i8`, default `-1` = Auto, valid `0..10`).
   - Persisted in `xmvsf_config.ini` as `stage_select=auto` or `stage_select=0..10`.
   - Exposed in `OverlayMenu` at index `22` (`STAGE SELECT` / `SELETOR FASE` / `ESCENARIO`) cycling `-1 -> 0 -> ... -> 10 -> -1`.
2. **Pre/Post-Frame Stage Lock (`src/runtime/main.cpp`):**
   - Before `runner.step_frame()`, capture `stage_pre_mode = bus.read16(0x00FF5104u)`.
   - Whenever `rt_cfg.stage_select >= 0 && rt_cfg.stage_select <= 10 && stage_pre_mode != 0x0008u`, write `bus.write8(0x00FF5113u, static_cast<u8>(rt_cfg.stage_select))` both before and immediately after `runner.step_frame()`.
   - Writing after `step_frame()` when `stage_pre_mode != 0x0008u` guarantees that Capcom's `sub_00BABC` random pick on the exact transition frame into Battle is overridden **before** `sub_06FFEA` loads stage assets on the next frame.
   - Changing `STAGE SELECT` mid-fight (`stage_pre_mode == 0x0008u`) intentionally does not mutate `0x00FF5113` mid-match (avoiding VRAM/scroll callback mismatch); the new stage applies cleanly on the next match or Reset.
3. **GGPO Rollback Determinism:**
   - `0x00FF5113` resides inside M68k Work RAM (`0xFF0000..0xFFFFFF`), which is already snapshotted and CRC-32 hashed in `FullMachineState`. Zero extra state fields or rollback overhead are required.

---

## 4. Verification Criteria

- Unit test `test_stage_select()` in `tests/test_core_hal.cpp` verifies default `-1`, `OverlayMenu` index `22` forward/backward wrap-around (`-1 <-> 0..10`), and `xmvsf_config.ini` round-trip persistence (`auto` and `0..10`).
- Zero compiler warnings under `-Wall -Wextra -Wpedantic -Wconversion -Wsign-conversion`.
- `ctest --test-dir build --output-on-failure` 100% PASS and `./build/xmvsf_rollback_bench --assets extracted` 100% bit-exact.
