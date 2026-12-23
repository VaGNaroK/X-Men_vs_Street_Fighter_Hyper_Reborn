# Feature Specification: Universal Air Dash

**Feature Branch**: `014-universal-air-dash`
**Created**: 2026-12-09
**Status**: Implemented

---

## 1. Overview

Provide an optional, clean-room, GGPO-deterministic **Universal Air Dash** system for *X-Men vs. Street Fighter: Hyper Reborn* (Capcom CPS-2, Euro `961004`), granting agile MvC2/MvC3-style air mobility to the 15 fighters who lack a native Capcom air dash (Ryu, Ken, Akuma, Wolverine, Sabretooth, Cyclops, Gambit, Juggernaut, Chun-Li, Charlie, Cammy, Dhalsim, Zangief, Zero Chun-Li, and Shadow), while leaving the 4 native air-dash fighters (Storm, Rogue, Magneto, and M. Bison) 100% untouched.

---

## 2. Functional Requirements

| ID | Requirement | Acceptance Criteria |
| :--- | :--- | :--- |
| **RF-01** | Selectable Air Dash mode (`Off`, `2-Way`, `8-Way`) in `OverlayMenu` and persisted in `extracted/xmvsf_config.ini` (`air_dash_mode=off\|2way\|8way`) | Defaults to `Off` (pure Arcade); persists across restarts |
| **RF-02** | Native Air-Dash Exclusion List: Storm (`0x04`), Rogue (`0x06`), Magneto (`0x0E`), Chun-Li (`0x16`), M. Bison (`0x1C`), Zero/SFA Chun-Li (`0x24`) | Excluded fighters run Capcom's native air-dash routines with zero interference |
| **RF-03** | Dual input trigger while airborne: double-tap `F, F` / `B, B` (10-frame tap window) **or** `3P` (`LB`) + direction | Does not conflict with 3v3 Assist (`LK+MK`/`MK+HK`), Hold-Tag (`LB` held 14f), or Team Hyper (`LB+LT` chord) |
| **RF-04** | Eligibility & safety guards: airborne (`$A4` in `{4, 6}`), in live battle (not Super Freeze `0xFF500A != 0`), not in hitstun/blockstun/hurt, not in special/hyper (`$A0 != 0x2A`), and `used == 0` | Strictly 1 air dash per jump; `used` resets to `0` immediately upon landing (`$A4 == 0`) |
| **RF-05** | Fixed-point physics burst (`11` frames): drives M68k `$14` (`vel_x`) and `$1C` (`vel_y`), suspends vertical fall during burst, and allows immediate cancel into air normals or air specials | Enables authentic *tri-dash* overheads and *cross-ups*; gravity restores cleanly on burst end or attack cancel |
| **RF-06** | Output-only visual feedback: crisp Capcom-style directional cyan/gold speed-burst ring & trail at launch coordinates | Visual-only; never mutates VRAM, CRAM, OBJ RAM, or fighter hitboxes/hurtboxes |
| **RF-07** | Full GGPO Rollback determinism via POD `AirDashSystem::Snapshot` in `net::FullMachineState` and `compute_full_state_crc32()` | With `Off`, `xmvsf_rollback_bench` stays 100% bit-exact (`CRC-32 0x1851F2EA`, 8-frame rollback `< 16.77 ms`) |
| **RF-08** | Comprehensive unit tests in `tests/test_core_hal.cpp` | Covers `Off` no-op, exclusion list, 2-Way & 8-Way triggers, 1-per-jump + landing reset, hitstun/special lockouts, attack-cancel exit, and rollback snapshot round-trip |

---

## 3. Non-Functional Requirements & Invariants

- **Clean-Room:** Zero Capcom ROMs, `.key`, `extracted/`, `recomp_out/`, `build/`, or screenshots tracked in Git.
- **Off by Default:** Pure Arcade gameplay is 100% identical when `air_dash_mode = Off`.
- **Zero-Warning C++20:** Compiles cleanly under `-Wall -Wextra -Wpedantic -Wconversion -Wsign-conversion`.
- **No Sprite/Hitbox Corruption:** Non-native air-dash characters do not have dedicated ROM air-dash sprites; keeping their active airborne pose + output-only speed-burst VFX guarantees zero hitbox, hurtbox, or animation lockups.

---

## 4. Verified CPS-2 M68k Fighter RAM Offsets

All offsets below are verified against `recomp_out/` and `src/hal/mvc2_team_system.cpp` for active Point fighter slots (`P1 = 0xFF4000`, `P2 = 0xFF4400`):

| Offset | Size | Meaning |
| :--- | :---: | :--- |
| `+$00` | `u8` | Active flag (`!= 0` when fighter is live) |
| `+$0C` | `u16` | World X position (integer pixels) |
| `+$10` | `u16` | World Y position (integer pixels) |
| `+$14` | `i32` | `vel_x` (16.16 fixed-point, px/frame) |
| `+$18` | `i32` | `acc_x` (16.16 fixed-point) |
| `+$1C` | `i32` | `vel_y` (16.16 fixed-point, px/frame; positive = upward in CPS-2) |
| `+$20` | `i32` | `acc_y` (16.16 fixed-point gravity) |
| `+$4B` | `u8` | Facing (`0` = facing right, `1` = facing left) |
| `+$52` | `u16` | `char_id2` (`0x00..0x24` even) |
| `+$A0` | `u8` | `action_state` (`0x2A` = special/hyper, `0x1E` = air recovery/knockdown) |
| `+$A4` | `u8` | `air_state` (`0` = ground, `2` = crouch, `4`/`6` = airborne) |
| `+$100` | `u16` | `hurt_state` (`!= 0` when hit/thrown) |
| `+$148` | `u8` | `hitstun` (`!= 0` in hitstun/blockstun) |
| `0xFF500A` | `u8` | Global Super Freeze active flag (`!= 0` during Super Flash) |
| `0xFFFA9C` | `u16` | Battle HUD active flag (`!= 0` during live round) |

---

## 5. Physics & Tuning Parameters

- **Burst duration:** `11` frames (`~184 ms` @ `59.64 Hz`).
- **Horizontal speed (2-Way & 8-Way cardinal):** `±8.5 px/frame` (`±0x00088000` in 16.16 fixed-point); back air dash slightly shorter (`±7.5 px/frame`, `9` frames).
- **Diagonal speed (8-Way only):** `(±6.5 px/frame, ±5.0 px/frame)` so Up-Forward / Down-Forward *tri-dash* trajectories feel snappy and controllable without overshooting the opponent.
- **Attack cancel:** If the player presses any attack button (`LP`/`MP`/`HP`/`LK`/`MK`/`HK`) after frame `2` of the burst (or `$A0` transitions into an air normal/special), the air-dash burst ends immediately while retaining `50%` forward momentum for natural air-combo drift.
- **Double-tap window:** `10` frames between rising directional edges (`F -> neutral -> F` or `B -> neutral -> B`).

---

## 6. Phased Implementation Plan

1. **Phase 1 — Core `AirDashSystem` (`include/xmvsf/hal/air_dash.hpp`, `src/hal/air_dash.cpp`) + Unit Tests:**
   - Implement `AirDashMode`, `AirDashSystem::Snapshot`, `pre_frame()` / `post_frame()`, exclusion list, double-tap & `3P+dir` triggers, 2-Way / 8-Way physics, attack-cancel, and unit tests in `tests/test_core_hal.cpp`.
2. **Phase 2 — Rollback, Menu, Config & Runtime Integration:**
   - Add `AirDashSystem::Snapshot` to `net::FullMachineState` and `compute_full_state_crc32()`.
   - Add `UNIVERSAL AIR DASH: OFF / 2-WAY / 8-WAY` to `OverlayMenu` (PT-BR + EN) and persist `air_dash_mode=` in `extracted/xmvsf_config.ini`.
   - Wire `air_dash_sys` into `src/runtime/main.cpp` and verify `xmvsf_rollback_bench` remains 100% bit-exact.
3. **Phase 3 — Output-Only Speed-Burst VFX & Live Feel Tuning:**
   - Render crisp directional cyan/gold air-dash burst ring + speed lines in `render_overlay_rgba()` (output-only) and play-test live across Ryu, Ken, Akuma, Wolverine, and Sabretooth.

---

## 7. Histórico de VFX, Animações & Referências de Rollback Git

Referência dos commits-chave que documentam a evolução do Dash Aéreo Universal e permitem retorno rápido (`git revert` / `git checkout`) caso seja necessário comparar ou restaurar o comportamento anterior:

| Commit | Descrição | Papel para Rollback / Referência |
| :--- | :--- | :--- |
| `43774c9` | `fix(runtime): log Pause Menu config changes in FlightRecorder and preserve toggles on manual F7/LoadState` | Telemetria `[MENU]` no `FlightRecorder` + proteção do `air_dash_mode` ao restaurar SaveState manual (`F7`/`LoadState`). |
| `fd83b6c` | `fix(stage-select): gate Stage Select override to active human game (0xFF5100 == 1) so Attract Intro is never glitched` | Base estável pré-mudança de VFX, com Attract Mode limpo e `7.552` funções nativas recompiladas. |
| `c77bd53` | `fix(air-dash): align forward air-dash streak VFX to upper back (-64 px) instead of legs (-46 px)` | **Último estado dos rastros brancos em overlay** (`render_overlay_rgba` com `body_y - 64` no dash frontal e `-46` no backdash) — ponto exato de retorno caso deseje voltar dos sprites nativos para os rastros brancos. |
| `43a9901` | `fix(air-dash): spawn Capcom's Super Jump sparkling cyan/blue pixel emitter (sub_065A20 -> 0x34) on Air Dash launch` | **Estado atual ativo:** substitui os rastros em overlay pelo emissor nativo de partículas azuis/ciano cintilantes do Super Jump da Capcom (`sub_065A20`, objeto `$24 = 0x0034`, `$4 = 2`, `$4E = 1`, `$50 = 14`), funcionando nas 8 direções com 100% de determinismo GGPO Rollback. |

### Elenco Coberto (Estado Atual)
- **Exclusões nativas (8-Way Capcom):** Storm (`0x04`) e Magneto (`0x0E`).
- **Híbridos (mantêm Air Dash frontal nativo + ganham Universal trás/diagonais/verticais):** Rogue (`0x06`), Chun-Li (`0x16`) e Zero Chun-Li (`0x24`, sem animação de cambalhota no backdash).
- **8-Way Universal Completo:** M. Bison (`0x1C`, poses de dash frente+trás) e todos os demais lutadores (Wolverine `kf[0..1]`, Ryu/Ken `kf[1..2]`, Gambit, Sabretooth, Juggernaut, Dhalsim, Akuma, Charlie/Shadow com backdash oficial `Bank 0x04 D1=0x02` apenas no dash para trás).
