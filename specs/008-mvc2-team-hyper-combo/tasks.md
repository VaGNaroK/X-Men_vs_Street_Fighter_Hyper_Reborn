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

## Bugfix: partners invisible / glitched sprites in live 3-bar play

Reported from live play: `LB+LT` fired the triple Hyper but only **2 fighters appeared** and the
2nd (Sabretooth) rendered with **garbled sprites**. Reproduced headlessly against the real
recompiled ROM (attract CPU fight forced into a Wolverine/Sabretooth/Ryu 3v3 team) and fixed four
root causes:

1. **`$40` sprite-list pointer never set (glitched partner body)** — the sprite emitter
   (`sub_01DDE2` → `sub_01E800`) bails out when `$40(A6) == 0`, and `$40` is only written by
   `sub_001AE6`/`sub_010380` when the native animation state machine advances. A held Team Hyper
   partner stays at `$A0 = 0`, and the `$A0..$21F` clear never touches `$8C`/`$40`, so Sabretooth
   kept a stale animation pointer with a NULL sprite list. `apply_animation_frame()` now reproduces
   `sub_001AE6` in C++ (`$34/$38/$3C/$3E/$40/$62/$66/$70..$7C` + hitbox boxes) for both partners,
   and the pose frame is applied at spawn.
2. **3rd fighter never reached OBJ RAM** — the runtime drew the virtual Partner 2 *after*
   `step_frame()`, but Capcom resets and consumes the draw list inside the frame
   (`sub_01DCE2` → `sub_00C010` → sprite emission), discarding the insertion every frame.
   `M68kContext::push32()` now submits it at the `JSR $0000C010` return addresses
   (`0x01EB50` / `0x01EC1E`), right before sprite emission; the runtime keeps only the `sub_00C0B6` tick.
3. **Shared camera scroll clobbered** — `sub_01E800` derives the shared OBJ scroll `$7A96/$7A98`
   from the fighter camera layer `$30/$32`; the fresh virtual slot had `$30 = 0`, zeroing the
   scroll for every fighter emitted after it. Partners now inherit the Point's `$30`/`$32`.
4. **Partners spawned outside the viewport** — `point_x - 35/-70 px` left them off-screen when the
   Point stood at the screen edge. `spawn_x_near_point()` reads the layer camera struct
   (`$01E7EC` table → `0xFF52CC`-style RAM), maps the visible window
   (`screen_x = world_x - camera_x - 64`) and spawns in front when there is no room behind;
   Assists use the same helper.

**Verification (headless, real ROM)**: sprite emission counter rises 46 → 73 for the virtual slot
and 73 → 128 for Partner 1 on the trigger frame; rendered PPM frames show 3 fighters with valid
sprites (Sabretooth included). `cmake --build build` (0 warnings), `ctest` (100% PASS),
`xmvsf_rollback_bench` bit-exact (`0x1851F2EA`).
