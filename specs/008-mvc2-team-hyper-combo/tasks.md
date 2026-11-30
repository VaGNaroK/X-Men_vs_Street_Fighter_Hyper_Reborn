# Tasks: 3-Character Simultaneous Team Hyper Combo (008)

- [x] **T1**: Audit Capcom's `0x011EDE` Variable Combination Hyper table, `sub_01140C` Super Flash, `sub_0100E2` OBJ palette offsets (`$48`/`$4A`), and `sub_00C010` sprite draw hooks in `recomp_out/`.
- [x] **T2**: Add `2 KB` deterministic virtual 3rd-fighter RAM (`0xFE0000..0xFE07FF`) to `hal::MemoryBus` and `hal::SaveState`.
- [x] **T3**: Add zero-overhead `M68kContext` Partner 2 tick (`0x00BFA8`) & draw (`0x01EB50`/`0x01EC1E`) hooks and wire them in `HybridRunner` + `src/runtime/main.cpp`.
- [x] **T4**: Implement `CheckTeamHyperCombo` (`LB+LT` or `HP+HK` with `meter >= 2`), dynamic 2-bar / 3-bar participant scaling, `kTeamHyperMoveTable` (`0x011EDE`), staggered offsets (`0 / -35 / -70`), startup invulnerability, exit without Point swap, and `0.45x` damage scaling + hitstun decay in `Mvc2TeamSystem`.
- [x] **T5**: Implement 3-strip MvC2 Super Flash overlay in `Mvc2TeamSystem::render_overlay_rgba()`, update `net::compute_full_state_crc32()`, and update runtime help text.
- [x] **T6**: Add unit tests in `tests/test_core_hal.cpp` covering 2-bar vs 3-bar Team Hyper, virtual `0xFE0000` Partner 2 spawn/CRAM/offsets, `0.45x` damage scaling, hitstun decay, exit without Point swap, and SaveState/Rollback determinism (`cmake --build build`, `ctest`, `xmvsf_rollback_bench`), then commit cleanly per `AGENTS.md`.

---

## Implementation Notes

- **Hook strategy**: instead of the optional `std::function` hook sketched in `plan.md`, the two `M68kContext` triggers call `dispatch_indirect(0x00C0B6u)` (tick) / `dispatch_indirect(0x004058u)` + `dispatch_indirect(0x003F4Eu)` (draw) directly. This goes through the existing `HybridRunner` dispatch table + interpreter fallback, needs zero `recomp_out/` edits, and is guarded by `mvc2_in_p2_hook` plus full register save/restore.
- **Meter**: all consumed stocks are deducted up-front by `Mvc2TeamSystem`; Capcom's native `sub_01140C` drain is clamped at zero (`0x0168B4..0x0168C4`), so no double-charge or byte underflow occurs.
- **CRC coverage**: `HybridRunner::CpuSnapshot` now also carries `mvc2_assist_shield_mask`, `mvc2_team_hyper_p2_mask` and `mvc2_in_p2_hook`; all eight new `TeamState` fields enter `compute_full_state_crc32()`.
- **Verification**: `cmake --build build` (0 warnings), `ctest --test-dir build --output-on-failure` (100%), `./build/xmvsf_rollback_bench --assets extracted` — 16 resim frames at depth 8 in **12.44 ms** (< 16.77 ms), CRC-32 `0x1851F2EA` identical before/after rollback.

## Bugfix: virtual Partner 2 walking backwards on its own

Observed in live 3-bar play: the 3rd fighter (Dhalsim) kept drifting backwards after the triple Hyper.
- **Cause 1**: the virtual fighter struct was zero-filled, but Capcom's native `sub_00FEB2` initializes `$82`/`$83` to `0x80` (**neutral input latches**). A zero latch is decoded as "hold back" by the animation selector (`0x07C7F2..0x07CB08`), producing a walk-backward animation. Hardware Partner 1 inherits native-initialized values, so only the virtual slot was affected.
- **Cause 2**: `$4 = 2` maps through ROM jump table `0x00C0E4` to a bare `RTS` at `0x00E46A`, so the virtual tick never advances `$A0 = 0x2A`. Exit detection based on `$A0 == 0` therefore never fired and the fighter lingered until the 240-frame safety timeout.
- **Fix**: `spawn_team_hyper_fighter()` now clears `$A0..$21F` and restores the full native neutral state (`$1/$2/$3`, `$44`, `$4B/$A3`, `$82/$83 = 0x80`, `$80/$84..$86`, `$F6`, `$160/$162`, `$32`, `$B0 = Point`, `$224 = Point`, Super meter mirror). Virtual Partner 2 now exits on a fixed 96-frame lifetime instead of `$A0`. Regression tests cover the neutral latches and the timed exit.
