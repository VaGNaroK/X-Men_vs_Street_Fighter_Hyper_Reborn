# Feature Specification: Training Mode (Infinite Timer & P2 Infinite HP)

- **Spec ID**: `006-training-mode`
- **Status**: `Implemented`
- **Primary Files**:
  - `include/xmvsf/hal/training_mode.hpp`, `src/hal/training_mode.cpp`
  - `include/xmvsf/hal/overlay_menu.hpp`, `src/hal/overlay_menu.cpp`
  - `include/xmvsf/net/rollback.hpp`, `src/net/rollback.cpp`
  - `src/runtime/main.cpp`, `tests/test_core_hal.cpp`

---

## 1. Overview & Goal
Provide an arcade-grade **Training Mode** selectable from the in-game Pause Menu (`TAB` / 3s `START` hold) and persisted in `extracted/xmvsf_config.ini`, allowing players to practice combos, test `SecretRoster` damage/speed, and drill *SF3: 3rd Strike* Parries without running out of time or knocking out Player 2.

## 2. Verified CPS-2 Memory Contract (`A5 = 0xFF8000`)
- **`0xFF5000`**: Round State (`0x08` = active live fight)
- **`0xFF5104`**: Game Mode (`0x0008` = Battle)
- **`0xFF5008`** (`-$2FF8(A5)`): Round Timer BCD (`0x99` = 99 seconds; verified at `00A4AC` & `0055C0`)
- **`0xFF5009`** (`-$2FF7(A5)`): Timer sub-second frame counter (`0x28` = 40 frames; verified at `00A4B2`)
- **Fighter Structs (`0xFF4000`, `0xFF4400`, `0xFF4800`, `0xFF4C00`)**:
  - `+0x06` (word): Hurt/dizzy state (`0x08`, `0x0C`)
  - `+0xA4` (byte): Posture (`0x06` = downed)
  - `+0xD5` (byte): Hitstun flag (`!= 0` while taking hits)
  - `+0xF1` (byte): Guard stun flag (`!= 0` while blocking)
  - `+0x210` / `+0x21A` (word): Real green HP & red recoverable HP (`0..144`)
  - `+0x212` / `+0x214`: Super gauge (`0..143`) & stock (`0..3`)
  - `+0x220` (byte): Tagged-out flag (`0` = active on-screen)
- **HUD HP Mirrors**: `0xFF5040` (P1), `0xFF5044` (P2)

## 3. Functional Requirements
- **FR-001 (Modes)**: Configurable in Pause Menu (`TRAINING MODE` / `training=` in `xmvsf_config.ini`):
  - `Off`: Standard arcade rules.
  - `P2Infinite` (`< P2 INF + TIMER >`): Infinite `99` round timer + Player 2 team infinite HP (never dies; regenerates smoothly back to `144` after combo ends).
  - `Full` (`< FULL (HP+SUPER) >`): Infinite `99` round timer + Both P1 & P2 teams infinite HP + Max `LV 3` Super Combo meter for both teams.
- **FR-002 (Infinite Timer)**: During live battle (`game_mode == 0x0008 && round_state == 0x08`), freeze `0xFF5008 = 0x99` and `0xFF5009 = 0x28` every frame so the timer never expires or shifts color.
- **FR-003 (Anti-KO Safety Floor & Post-Combo Regeneration)**:
  - Before `runner.step_frame()`, if a protected active fighter's green HP (`$210`) drops below `56`, immediately refill green HP, red HP, and HUD mirror to `144` so no single hit or Hyper Combo can trigger KO.
  - Keep tagged-out partners on protected teams topped up to `144`.
  - After `45` frames (`~0.75s`) out of hitstun/knockdown/guardstun, smoothly regenerate HP (`+6 HP/frame`) back to `144` while displaying real damage taken during the combo.
- **FR-004 (Compact Bottom-Center Damage HUD)**: Render a non-intrusive bottom-center badge showing `TRAINING` (or `DMG: XX  HIT: YY` when landing hits on P2) clear of life bars, timer, Super gauges, and `PARRY!` callouts.

## 4. Determinism & Rollback Contract
- `TrainingSystem::Snapshot` is embedded inside `FullMachineState` (`has_training`, `training`) and hashed in `compute_full_state_crc32()`.

## 5. Verification Criteria
- Unit test `test_training_mode()` verifies timer freeze (`0x99`/`0x28`), P2 anti-KO floor, post-combo HP regeneration, damage tracking, Full mode P1+P2+Super LV3, and snapshot round-trip.
- `cmake --build build` (0 warnings), `ctest` (100% pass), and `xmvsf_rollback_bench` (100% bit-exact CRC-32 `< 16.77 ms`).
