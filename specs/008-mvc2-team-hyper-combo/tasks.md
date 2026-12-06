# Tasks: 3-Character Simultaneous Team Hyper Combo (008)

- [x] **T1**: Audit Capcom's `0x011EDE` Variable Combination Hyper table, `sub_01140C` Super Flash, `sub_0100E2` OBJ palette offsets (`$48`/`$4A`), and `sub_00C010` sprite draw hooks in `recomp_out/`.
- [x] **T2**: Add `2 KB` deterministic virtual 3rd-fighter RAM (`0xFE0000..0xFE07FF`) to `hal::MemoryBus` and `hal::SaveState`.
- [x] **T3**: Add zero-overhead `M68kContext` Partner 2 tick (`0x00BFA8`) & draw (`0x01EB50`/`0x01EC1E`) hooks and wire them in `HybridRunner` + `src/runtime/main.cpp`.
- [x] **T4**: Implement `CheckTeamHyperCombo` (`LB+LT` or `HP+HK` with `meter >= 2`), dynamic 2-bar / 3-bar participant scaling, `kTeamHyperMoveTable` (`0x011EDE`), staggered offsets (`0 / -35 / -70`), startup invulnerability, exit without Point swap, and `0.45x` damage scaling + hitstun decay in `Mvc2TeamSystem`.
- [x] **T5**: Implement 3-strip MvC2 Super Flash overlay in `Mvc2TeamSystem::render_overlay_rgba()`, update `net::compute_full_state_crc32()`, and update runtime help text.
- [x] **T6**: Add unit tests in `tests/test_core_hal.cpp` covering 2-bar vs 3-bar Team Hyper, virtual `0xFE0000` Partner 2 spawn/CRAM/offsets, `0.45x` damage scaling, hitstun decay, exit without Point swap, and SaveState/Rollback determinism (`cmake --build build`, `ctest`, `xmvsf_rollback_bench`), then commit cleanly per `AGENTS.md`.

---

## Implementation Notes

- **Hook strategy**: the virtual Partner 2 sits outside Capcom's 4 hardware fighter slots, so no native per-frame loop ever ticks/draws it. Headless tracing proved the address-based triggers (`push32(0x00BFA8)` / `rts` to `0x01EB50`) **never fire in live combat**. The runtime now calls `M68kContext::run_mvc2_partner2_pass(false/true)` explicitly each frame; it dispatches `sub_00C0B6` (tick) / `sub_004058` + `sub_003F4E` (draw) through the existing dispatch table with a full register save/restore and a reentrancy guard. Zero `recomp_out/` edits.
- **Input rule**: `LB+LT` is the only Team Hyper trigger. `HP+HK` is reserved for Capcom's native Tag-In swap and must never be stolen (live playtest regression). Keyboard: P1 `Q+E`, P2 `Num0+Num.`.
- **Stability**: the virtual slot **stays frozen at `$4=2`** — releasing it to `$4=0` puts it under normal player control, which made it walk backwards and could drive character routines into an infinite loop (window hang, `SIGKILL`). `run_mvc2_partner2_pass()` now uses a bounded 30000-cycle budget with a local yield callback, and the 3rd fighter gets a tiny deterministic hover so it visibly charges instead of walking.
- **Meter**: all consumed stocks are deducted up-front by `Mvc2TeamSystem`; Capcom's native `sub_01140C` drain is clamped at zero (`0x0168B4..0x0168C4`), so no double-charge or byte underflow occurs.
- **CRC coverage**: `HybridRunner::CpuSnapshot` now also carries `mvc2_assist_shield_mask`, `mvc2_team_hyper_p2_mask` and `mvc2_in_p2_hook`; all eight new `TeamState` fields enter `compute_full_state_crc32()`.
- **Wolverine Berserker Barrage regression**: installing `$D6=08` (Berserker Barrage) in a *held* partner slot made its hitbox re-fire forever and froze the game (2-bar Hyper, only 2 fighters visible). Team Hyper partners now hold a posed `$A0=0 / $259=0 / $D6=0` state with startup invulnerability only; the Point keeps the authentic ROM hyper move from `0x011EDE`. Both partners exit on the fixed 96-frame lifetime.
- **3rd-fighter C++20 animation**: the virtual slot stays frozen at `$4=2` (no M68k state machine), but `update_team_hyper_post()` reproduces `sub_010380`'s ROM-table pose selection in pure C++: it reads the per-character frame table at `0x08A918`, advances an 8-phase counter from the Hyper lifetime, and writes `$8C` (animation pointer) + `$85` (frame index) + `$68` (hitbox table pointer) each frame. Verified against the real ROM (Juggernaut `0xC3110/0xC482C/...`, Wolverine `0xA50CC/0xA51C4/...`). No native code is executed for the 3rd fighter, so no loop can freeze the game.
- **Verification**: `cmake --build build` (0 warnings), `ctest --test-dir build --output-on-failure` (100%), `./build/xmvsf_rollback_bench --assets extracted` — 16 resim frames at depth 8 in **12.18 ms** (< 16.77 ms), CRC-32 `0x1851F2EA` identical before/after rollback. Recompiled with all harvested seeds: **3249 functions**.

## Bugfix: virtual Partner 2 walking backwards on its own

Observed in live 3-bar play: the 3rd fighter (Dhalsim) kept drifting backwards after the triple Hyper.
- **Cause 1**: the virtual fighter struct was zero-filled, but Capcom's native `sub_00FEB2` initializes `$82`/`$83` to `0x80` (**neutral input latches**). A zero latch is decoded as "hold back" by the animation selector (`0x07C7F2..0x07CB08`), producing a walk-backward animation. Hardware Partner 1 inherits native-initialized values, so only the virtual slot was affected.
- **Cause 2**: `$4 = 2` maps through ROM jump table `0x00C0E4` to a bare `RTS` at `0x00E46A`, so the virtual tick never advances `$A0 = 0x2A`. Exit detection based on `$A0 == 0` therefore never fired and the fighter lingered until the 240-frame safety timeout.
- **Fix**: `spawn_team_hyper_fighter()` now clears `$A0..$21F` and restores the full native neutral state (`$1/$2/$3`, `$44`, `$4B/$A3`, `$82/$83 = 0x80`, `$80/$84..$86`, `$F6`, `$160/$162`, `$32`, `$B0 = Point`, `$224 = Point`, Super meter mirror). Virtual Partner 2 now exits on a fixed 96-frame lifetime instead of `$A0`. Regression tests cover the neutral latches and the timed exit.

## Feature: hardware partner also executes the hyper (3-fighter attack)

- The hardware Partner 1 is ticked by Capcom's 4-slot loop, so it can run its own hyper:
  `spawn_team_hyper_fighter()` now installs the ROM non-throw hyper move for it
  (`$A0 = 0x2A`, `$259 = 0x0C`, `$D6/$4D/$4C` from the `0x011EDE` table) and points `$B0` at the
  **opponent** Point so its hitboxes register on the enemy. The virtual Partner 2 stays posed
  (it is frozen at `$4=2` and never ticked natively).
- Re-fire guard: `update_team_hyper_post()` caps the partner at `kTeamHyperPartnerAttackFrames`
  (80) frames in `$A0 = 0x2A`; when the cap is hit (or the action state leaves 0x2A) it clears
  `$A0`/`$D6`/`$259` and zeroes the hitboxes, so the old Berserker Barrage infinite-hit freeze
  cannot come back. New deterministic field `team_hyper_partner_frames` is hashed in
  `compute_full_state_crc32()`.
- Fix: `$52 == 0x00` is **Wolverine**, not an invalid id. The "stale member" repair now only
  triggers for uninitialised members or out-of-roster/odd ids, so a Wolverine partner is no longer
  silently replaced during the Team Hyper.
- Headless real-ROM verification (Cyclops / Wolverine / Sabretooth): partner enters `$A0 = 0x2A`
  (Berserker Barrage), the hyper ends after ~95 frames, the opponent loses HP, and the Point jumps
  right after (responsive). Build 0 warnings, ctest 100%, rollback bit-exact 12.57 ms.

## Bugfix: virtual Partner 2 visibility (`$46` OBJ priority)

- **Root cause**: `sub_01DE48` / `sub_01E004` reads `$46(A0)` and indexes `0x01DFF4` to encode the 3-bit CPS-2 OBJ priority (`spr_prio = (xw >> 13) & 7`). Point (`0xFF4000`) and hardware Partner 1 (`0xFF4800`) have `$46 = 0x0C` (`spr_prio = 6`), above all stage scroll layers (`prio_ctrl = 0x5310`: `sc1 = 1, sc2 = 3, sc3 = 5`). Virtual Partner 2 (`0xFE0000` / `0xFE0400`) started with zeroed RAM (`$46 = 0x00` → `spr_prio = 0`), so `PpuRenderer` (`spr_prio >= (cell & 7)`) occluded its sprites behind the stage background.
- **Fix**: `spawn_team_hyper_fighter()` now copies `$46` from Point (fallback `0x0C` if zero) without touching the native animation stepper (`$34/$38/$3E/$85`). Regression check added in `tests/test_core_hal.cpp` (`bus.read8(0xFE0046u) == 0x0Cu`).
- **Verification**:
  - `cmake --build build`: 0 warnings.
  - `ctest --test-dir build --output-on-failure`: 100% passed.
  - `./build/xmvsf_rollback_bench --assets extracted`: 100% bit-exact (`0x1851F2EA`), 8-frame rollback **12.15 ms** (< 16.77 ms).
  - Headless real-ROM verification: `FE0046 = 0x0C`, `prio0 = 0`, `prio6 = 13`, `th_dur = 95` frames, `ended = 1`, `jumped = 1`.

## Upgrade: Full 3-Fighter Triple Hyper Execution (LB+LT Xbox 360 Layout)

- **Phase 1 (`5e7dbe6`)**: Added deterministic 4-frame `LB + LT` chord tolerance (`team_hyper_chord_buf`) for reliable triggering between digital `LB` (`b4`) and analog `LT` (`a2`) on Xbox 360 / USB arcade sticks, suppressing 3P/3K quick-taps on trigger.
- **Phase 2 (`274adfb`)**: Virtual Partner 2 (`0xFE0000` / `0xFE0400`) now executes its own ROM-verified non-throw Hyper Combo (`0x011EDE`, `$A0=0x2A`, `$259=0x0C`, `$B0=opponent`, `$4=0`) inside a bounded 15,000-cycle/frame native `sub_00C0B6` tick with neutral latches (`$82/$83=0x80`), an 80-frame re-fire cap (`team_hyper_p2_attack_frames`), and automatic re-freeze to `$4=2` on completion or budget hit.
- **Phase 3 (`3fac328`)**: Pinned Hardware Partner 1 `$48` to `6`/`9` (`0x914240`/`0x9142A0`) during Triple Hyper so it stays distinct from Virtual Partner 2's CRAM block (`$48=12`/`15`, `0x914300`/`0x914360`).
- **Phase 4**: All new `TeamState` fields (`team_hyper_chord_buf`, `team_hyper_p2_attack_frames`, `orphan_partner_frames`) hashed in `compute_full_state_crc32()`, unit tests added in `tests/test_core_hal.cpp`, and headless real-ROM run verified all 3 fighters executing real Hyper Combos (`th_dur=95f`, `opp_hp=144->118`, `p2_moved=95`, `ended=1`, `jumped=1`), 0 warnings, `ctest` 100%, rollback bit-exact **12.28 ms**.

### Known-good reference
- `b9c1aec` — hardware partner executes its own hyper + re-fire guard + Wolverine `$52=0x00` fix.
- `07b51c8` — virtual Partner 2 also submitted at the native sprite-emitter call sites.
