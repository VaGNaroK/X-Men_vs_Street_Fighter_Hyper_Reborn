# Implementation Tasks: 3v3 Team Mode with MvC2-Style Assists

- **Spec ID**: `007-mvc2-3v3-assists`
- **Plan Reference**: [plan.md](file:///home/vagnarok/xmvsf/specs/007-mvc2-3v3-assists/plan.md)

---

## Phase 1: Foundations, Inputs & Rollback Contract
- [x] **T1.1**: Extend `hal::PlayerInput` (`include/xmvsf/hal/input.hpp`) with `assist1` and `assist2`; map `LB`/`LT` (Gamepad when 3v3 active) and `Q`/`E` (P1) + `Numpad 0`/`.` (P2) in `src/hal/input_manager.cpp`.
- [x] **T1.2**: Pack `assist1`/`assist2` into spare bits `12..13` of `net::FrameInput` (`include/xmvsf/net/rollback.hpp`, `src/net/rollback.cpp`).
- [x] **T1.3**: Create `include/xmvsf/hal/mvc2_team_system.hpp` and `src/hal/mvc2_team_system.cpp` with `TeamMode` (`Arcade2v2`, `Mvc2_3v3`), `TeamMember[3]`, `FighterRoleState`, and `Mvc2TeamSystem::Snapshot`.
- [x] **T1.4**: Add `TEAM MODE` (`< 2V2 ARCADE >` / `< 3V3 MVC2 >`) to `OverlayMenu` and persist `team_mode=` in `extracted/xmvsf_config.ini`.
- [x] **T1.5**: Embed `Mvc2TeamSystem::Snapshot` in `net::FullMachineState` and `compute_full_state_crc32()`; register `mvc2_team_system.cpp` in `CMakeLists.txt`.

## Phase 2: 3-Pick Character Select, Slot Multiplexer & 3-Member KO
- [x] **T2.1**: Audit exact Character Select lock/done offsets (`0xFF5140`) and KO-swap routine (`sub_00E3FC`) + ROM character/palette tables (`0x001145A8`) in `recomp_out/`.
- [x] **T2.2**: Implement 3-pick Character Select interception (`Pick 1 -> Pick 2 -> Pick 3`) with full `SecretRoster` (Zero Chun-Li & Shadow) support and 3-member selection strip overlay.
- [x] **T2.3**: Implement 0-frame `load_member_into_inactive_slot()` using verified ROM character tables (`0x08A964..0x08BC6C`) and 3-palette CRAM loader (`0x001145A8`).
- [x] **T2.4**: Implement 3-member KO auto-promotion (suppress round end on 1st KO by promoting Member #3 into dead/inactive HW slot so Capcom's native `sub_00E3FC` swaps Member #3 in on 2nd KO, ending round only on 3rd KO).
- [x] **T2.5**: Implement passive red-HP regeneration for off-screen benched reserve (`+1 HP / 8 frames` up to `red_hp`) and stacked 3v3 battle reserve HUD.

## Phase 3: Assist State Machine & Per-Character Move Table
- [ ] **T3.1**: Audit Capcom's character action/special-move dispatch table and Partner Tag-In spawn routine in `recomp_out/`.
- [ ] **T3.2**: Populate `kAssistMoveTable` for all 17 roster characters + Shadow (`0x20`) + Zero Chun-Li (`0x24`).
- [ ] **T3.3**: Implement Assist FSM (`CHAR_INACTIVE -> CHAR_ASSIST_ENTER -> CHAR_ASSIST_ATTACK -> CHAR_ASSIST_EXIT -> CHAR_INACTIVE`) triggered by Assist 1 / Assist 2 taps with per-member cooldowns.
- [ ] **T3.4**: Verify and enforce same-team pushbox exclusion between Point and active Assist.

## Phase 4: Happy Birthdays & `CHAR_ASSIST_HIT` Interruption
- [ ] **T4.1**: Audit Capcom's hitbox-vs-hurtbox collision loop (`sub_014C34` callers) in `recomp_out/` and add deterministic dual-target collision hook (`Point` + `Assist`) in `HybridRunner` / `Mvc2TeamSystem`.
- [ ] **T4.2**: Implement `CHAR_ASSIST_HIT` interruption rule: lose exit invulnerability, apply `1.35x` Assist Punish damage multiplier, double cooldown penalty, and transition automatically to `CHAR_ASSIST_EXIT` after knockdown recovery (or `CHAR_KO` if HP hits `0`).
- [ ] **T4.3**: Verify projectiles fired by Assists survive after `CHAR_ASSIST_EXIT` and check hitboxes against both opponent Point and opponent Assist.

## Phase 5: Manual Tag-In, Stacked 3v3 HUD & Cross-Feature Integration
- [ ] **T5.1**: Implement Manual Tag-In (Hold `Assist 1` / `Assist 2` for `18f`) swapping requested reserve into `CHAR_POINT` via native entry attack.
- [ ] **T5.2**: Implement stacked 3v3 top HUD (1 large Point bar + 2 compact reserve bars + 3 mini portraits per side using free palettes `240..247`, cooldown bars, and `K.O.` badges).
- [ ] **T5.3**: Ensure full synergy with `ParrySystem` (parrying opponent Assists) and `TrainingSystem` (all 3 P2 members immortal + damage tracking).

## Phase 6: Verification & Mandatory Git Commit Gate
- [ ] **T6.1**: Add `test_mvc2_3v3_system()` in `tests/test_core_hal.cpp` covering 3-member KO chain, Assist FSM, `CHAR_ASSIST_HIT` 1.35x damage, Happy Birthday dual-hit, and `Snapshot` round-trip.
- [ ] **T6.2**: Verify `cmake --build build` (0 warnings), `ctest --test-dir build --output-on-failure` (100% PASS), and `./build/xmvsf_rollback_bench --assets extracted` (100% bit-exact `< 16.77 ms`).
- [ ] **T6.3**: Audit `git status --short` (zero proprietary assets) and commit cleanly per `AGENTS.md`.
