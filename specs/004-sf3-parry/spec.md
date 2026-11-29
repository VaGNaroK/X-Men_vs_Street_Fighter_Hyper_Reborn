# Feature Specification: Street Fighter III: 3rd Strike Parry Mechanic

- **Spec ID**: `004-sf3-parry`
- **Status**: `Implemented`
- **Primary Files**:
  - `include/xmvsf/hal/parry_system.hpp`, `src/hal/parry_system.cpp`
  - `include/xmvsf/audio/audio_system.hpp`, `src/audio/audio_system.cpp`
  - `tests/test_core_hal.cpp` (`test_parry_system`)

---

## 1. Overview & Goal
Integrate the iconic *Street Fighter III: 3rd Strike* **Parry** system into *X-Men vs. Street Fighter* by hooking Capcom's native guard-eligibility pipeline (`$147(A6)` in `sub_01585A` / `sub_0157FA`), giving both players authentic ground, low, air, and multi-hit Super Parry gameplay with crisp audiovisual feedback and full rollback determinism.

## 2. CPS-2 Memory & Hook Contract
- **Round State (`0xFF5000`)**: `0x08` = active live fight.
- **Fighter Struct Offsets (`0xFF4000` P1 Point / `0xFF4400` P2 Point)**:
  - `+0x3E`: Animation timer (set to `1` on parry to cancel blockstun immediately)
  - `+0x4E` / `+0x85`: Hitstop / freeze timers (`12f` defender, `16f` attacker)
  - `+0xA0`: Action state (`0x24` ground guard, `0x26` air guard)
  - `+0xA3`: Facing direction (`1` = facing right when `opp_x >= my_x`, `0` = facing left; verified in `sub_012604`)
  - `+0xA4`: Posture (`0x04` airborne)
  - `+0xD5`: Hitstun state
  - `+0xE2`: Incoming attack height (`0x02` high, `0x04` low, `0x00` mid)
  - `+0xE4`, `+0xF1`, `+0x13A`: Guard stun / flag / timer (cleared on parry)
  - `+0x11C`: Guard contact counter (detects exact frame of impact)
  - `+0x147`: Capcom native auto-guard hook (`sub_01585A` + `sub_0157FA`)
  - `+0x210` / `+0x21A`: Real green HP & red recoverable HP (restored for `0` damage & `0` chip)
  - `+0x212` / `+0x214`: Super gauge (`+14` meter on parry) & stock (`0..3`)

## 3. Functional Requirements
- **FR-001 (Modes & Timing Windows)**: Configurable in Pause Menu (`SF3 PARRY` / `parry=` in `xmvsf_config.ini`):
  - `Classic`: `10f` ground / `8f` air window (`10f` whiff cooldown)
  - `Easy`: `15f` ground / `12f` air window (`6f` whiff cooldown)
  - `Off`: Completely disabled (`$147` untouched)
- **FR-002 (Directional Inputs, Freeze Buffering & Cancels)**:
  - Tap **Forward** (relative to `$A3` facing: `Right` when `$A3 != 0`, `Left` when `$A3 == 0`) to arm High/Mid/Air Parry (tolerates accidental `Up` diagonal on D-Pad/thumbstick).
  - Tap **Down** (grounded) to arm Low Parry.
  - Active Parry windows do **not** decay during Hitstop / Parry Freeze (`$85 > 0`), allowing authentic SF3 freeze-buffering for multi-hit Super Parries.
  - Pressing any attack button or Back cancels an active parry window; cooldown prevents mash-parrying except during chained Multi-Hit Super Parries.
- **FR-003 (Zero Damage, Pushback Cancel & Frame Advantage)**:
  - On contact while armed for the matching attack height (`$E2`), restore `$210`/`$21A` (0 damage & 0 chip damage), cancel pushback, clear blockstun (`$3E=1`, `$13A/$F1/$E4=0`), apply `12f` defender / `16f` attacker Parry Freeze (`$4E`/`$85`), and grant `+14` Super meter (`$212`).
- **FR-004 (Multi-Hit Super Parry Chains)**:
  - Successful parry resets cooldown immediately so players can rhythmically parry multi-hit Supers (e.g., Shinku Hadouken, Optic Blast) and increment the combo counter (`2X PARRY!`, `3X PARRY!`, ...).
- **FR-005 (Audiovisual Feedback)**:
  - Electric-cyan CRAM palette flash on the parrying fighter.
  - Expanding spark ring + on-screen callout (`PARRY!`, `AIR PARRY!`, `LOW PARRY!`, `NX PARRY!`).
  - Synthesized 48 kHz crystalline metallic SF3-style chime mixed lock-free in `AudioSystem`.

## 4. Determinism & Rollback Contract
- `ParrySystem::Snapshot` (including `armed_slot = {0xFF, 0xFF}` default sentinel, directional history, cooldowns, freeze/flash timers, and chain counters) is serialized inside `FullMachineState`.
- Host audio chime triggers are non-mutating side effects that do not affect simulation state.

## 5. Verification & Acceptance Criteria
- Unit test `test_parry_system()` in `tests/test_core_hal.cpp` verifies window arming, high/low/air matching, chip-damage restoration, blockstun cancel, Super meter gain, multi-hit chain reset, and snapshot round-trip.
- `ctest` 100% pass, `xmvsf_rollback_bench` 100% bit-exact (`CRC-32 = 0x8975EA91`), and live playtest verified with 0 warnings.
