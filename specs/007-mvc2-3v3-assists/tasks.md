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
- [x] **T3.1**: Audit Capcom's character action/special-move dispatch table (`sub_011F2A` / `0x011F66`), Partner Tag-In swap (`sub_010250` / `sub_00FF98`), and `sub_011C40` shield hook in `recomp_out/`.
- [x] **T3.2**: Populate `kAssistMoveTable` for all 17 roster characters + Shadow (`0x20`) + Zero Chun-Li (`0x24`) from verified ROM `VarCounter_011F66` entries.
- [x] **T3.3**: Implement Assist FSM (`CHAR_INACTIVE -> CHAR_ASSIST_ENTER -> CHAR_ASSIST_ATTACK -> CHAR_ASSIST_EXIT -> CHAR_INACTIVE`) triggered by `LP+LK` (Assist 1 `A1`) and `MP+MK` (Assist 2 `A2`) with per-member cooldowns (`120f` normal / `240f` hit).
- [x] **T3.4**: Verify and enforce same-team pushbox exclusion between Point and active Assist (verified in `sub_010792`: pushbox checks `$B0` opponent only; `00C31E` auto-isolates player input on `$221==1`).

## Phase 4: Happy Birthdays & `CHAR_ASSIST_HIT` Interruption
- [x] **T4.1**: Verify Capcom's 4-slot fighter update (`00BEC6..00BF18`) and sprite draw (`00C03E..00C0B4`) with `M68kContext::mvc2_assist_shield_mask` shielding `0xFF4800`/`0xFF4C00` from `sub_011C40` auto-swap.
- [x] **T4.2**: Implement `CHAR_ASSIST_HIT` interruption rule: lose exit invulnerability (`$106 = 0`), apply `1.35x` Assist Punish damage multiplier, double cooldown penalty (`240f`), and transition automatically to `CHAR_ASSIST_EXIT` after knockdown recovery (or `CHAR_KO` if HP hits `0`).
- [x] **T4.3**: Live-test projectiles fired by Assists surviving after `CHAR_ASSIST_EXIT` and Happy Birthday simultaneous hits on both opponent Point and Assist.
  - **Projectile survival guarantee**: a full `CHAR_ASSIST_ENTER -> ATTACK -> EXIT -> deactivate` cycle (plus 0-frame reserve multiplexing) only writes inside the four native `0x400`-byte fighter structs and the `0xFF50B0..B7` mirror words, so any native projectile/entity struct (which lives outside the fighter structs) survives the Assist leaving. Covered by `test_mvc2_cross_feature_synergy()` §2 (Work RAM no-clobber scan).
  - **Happy Birthday**: Capcom registers every hit against the attacker's `$B0(A6)` target (verified in `recomp_out` `sub_015482` / `sub_07CB54`), i.e. only the opponent Point. `hal::mirror_pending_hits_to_assists()` now mirrors the pending-hit record (`$87` id, `$88` attacker, `$80/$81/$85` impact animation) from each team's Point onto its live Assist **immediately before** Capcom's damage pass (`JSR $0007C600`, return `0x00A50A`), wired through `M68kContext::push32` with zero `recomp_out/` edits. Capcom's own `sub_07C664` + `sub_07C780`/`sub_07C79E` + `sub_014BA4` then resolve the same attack on both fighters in the same frame with native damage/hitstun/knockback. Covered by `test_mvc2_cross_feature_synergy()` §1 (mirror + gating + real `push32` hook dispatch).
  - **Live evidence from the real ROM (12,000 attract-demo frames, recompiled native runner)**: the `$87`/`$88` record lasts exactly **1 frame** (74 records, max run = 1) and is set on the Point by both fighters (`$88 = 0xFF4400`) and projectiles (`$88 = 0xFFDBC0` with `$52 = 0x0016` Chun-Li, `$FFD680`/`$FFD740` with `$52 = 0x0012` Ryu), confirming the attacker struct carries the owner char id that `sub_07C79E` maps to the opponent slot. With an injected 3v3 Assist call during the live CPU fight, the on-screen Assist took a native **20-damage** hit (`144 -> 124`) at frame 7347 from projectile attacker `0xFFDA40` (`$88` mirrored), i.e. a real Happy Birthday hit that vanilla registration can never produce.

## Phase 5: Manual Tag-In, Stacked 3v3 HUD & Cross-Feature Integration
- [x] **T5.1**: Implement Direct Manual Tag-In (Hold `LB`/`LT` >= `12f` ~200ms -> Direct Tag `A1`/`A2`) and quick-tap `LB` -> `3P` (Forward Dash) / `LT` -> `3K` (Super Jump).
- [x] **T5.2**: Enhance stacked 3v3 top HUD with live `AST!` / `HIT!` badges, 2px cooldown progress bar, and Hold-Tag charge bar below each reserve bar (`A1` / `A2`).
- [x] **T5.3**: Ensure full synergy with `ParrySystem` (parrying opponent Assists) and `TrainingSystem` (all 3 P2 members immortal + damage tracking).
  - **Parry vs. opponent Assists**: `ParrySystem::post_frame` now resolves the *actual* attacker via `find_attacking_slot()` (active fighter whose `$B0` points at the defender while executing `$A0 == 0x2A`), so the 16f Parry Freeze lands on the opponent Assist instead of always on their Point; defender still gets the 12f freeze, zero damage and `+14` meter. Covered by `test_mvc2_cross_feature_synergy()` §3.
  - **Training Mode 3v3**: `TrainingSystem::bind_team_system()` keeps all 3 P2 members immortal — off-screen `TeamMember` bank reserves are refilled to `144` every frame (`Mvc2TeamSystem::refill_bench_hp()`), and an on-screen Assist is treated as a live teammate (safety floor `56`, absolute anti-KO refill, `+6 HP/frame` regen after 45 idle frames) while its damage is folded into `p2_combo_dmg`/`p2_last_hit_dmg` for the damage HUD. Bound in `src/runtime/main.cpp`. Covered by `test_mvc2_cross_feature_synergy()` §4.

## Phase 6: Verification & Mandatory Git Commit Gate
- [x] **T6.1**: Add `test_mvc2_3v3_system()` in `tests/test_core_hal.cpp` covering 3-pick select, Direct Tag-In (`LB`/`LT` hold), Assist FSM (`LB`/`LT` tap), `CHAR_ASSIST_HIT` 1.35x damage, 3-member KO auto-promotion, and `Snapshot` round-trip.
  - Also `test_mvc2_cross_feature_synergy()`: Happy Birthday pending-hit mirror (+ `push32` hook wiring, gating & strike range), Assist projectile survival (Work RAM no-clobber scan), SF3 Parry vs. opponent Assist (16f freeze on the Assist) and Training Mode protecting all 3 P2 members + tracking Assist damage.
- [x] **T6.2**: Verify `cmake --build build` (0 warnings), `ctest --test-dir build --output-on-failure` (100% PASS), and `./build/xmvsf_rollback_bench --assets extracted` (100% bit-exact `< 16.77 ms`).
- [x] **T6.3**: Audit `git status --short` (zero proprietary assets) and commit cleanly per `AGENTS.md`.

## Bugfix: Assist summons the fighter already on screen after Tag-In

Reported live with Wolverine / Cyclops / Sabretooth: after tagging **Sabretooth** in, `LP+LK`
(Assist 1) summoned **Sabretooth again** (already the Point) with glitched sprites instead of the
old Point.

- **Cause**: the native tag (`sub_010250`) flips `$220` and moves the character between the two
  hardware slots, but *not* the way the bookkeeping assumed: after the swap the Partner slot
  (`0xFF4800`) kept the previous partner's character instead of receiving the old Point.
  `post_frame()` blindly swapped `slot_member[]`, so `slot_member[1]` no longer matched the
  fighter physically in the slot. `begin_assist_call()` then skipped the 0-frame remultiplex
  (`slot_member[1] == target_member`) and launched whatever was in the slot — the tagged-in
  fighter, duplicated on screen.
- **Fix**:
  - `post_frame()` now resynchronizes `slot_member[0..1]`/`point_index` from the real HW char ids
    (`$52` at `0xFF4000`/`0xFF4800`, via `member_for_char()`) after a tag swap.
  - `begin_assist_call()` and `trigger_direct_tag_in()` decide whether to reload the Partner slot
    from the **hardware `$52`**, not from the bookkeeping index. The outgoing fighter's HP is
    banked into whoever is physically resident.
- **Verification**: headless real-ROM probe (Wolverine/Cyclops/Sabretooth, hold `LT` → tag
  Sabretooth in → `LP+LK`): after the tag `point_index=2, slots={2,1}`, and Assist 1 loads
  **Wolverine** (`$52 = 0x00`) with `active_assist_index = 0`. Regression test added in
  `test_mvc2_cross_feature_synergy()` §5.

## Bugfix: Assist sprite "patchwork" when the slot changes character

Reported live (screenshot): a summoned Assist rendered with a head/body from **two different
fighters** (e.g. blue head + yellow body).
- **Cause**: `load_member_into_partner_slot()` updated the character id, sprite bank (`$47`),
  animation table (`$6C`), hitboxes (`$68`) and palettes, but **not** the animation state
  (`$80`/`$81` requested id, `$8C` frame pointer, `$40` sprite-list pointer, `$34`/`$38`/`$3C`/`$3E`
  timers, `$70..$7C` hitbox boxes). The slot therefore kept the previous occupant's frame/sprite
  list while already using the new character's sprite bank -> mixed sprites until the native
  routine happened to refresh it.
- **Fix**: the slot load now clears that animation state and seeds a valid pose frame for the
  incoming character (`init_character_pose()`), so the first drawn frame already belongs to the
  new fighter. Applies to Assist calls, manual Tag-In and KO auto-promotion (all share the helper).
- **Verification**: headless real-ROM probe (Partner slot holding Zangief, Assist 1 = Ken):
  before `$8C = 0x0A50CC` (Zangief stale) while `$52 = 0x14` (Ken) -> rendered Zangief; after
  `$8C = 0x0D549C`, `$40 = 0x26E58E` and the rendered sprites are Ken's. Regression test added in
  `test_mvc2_cross_feature_synergy()` §6.
