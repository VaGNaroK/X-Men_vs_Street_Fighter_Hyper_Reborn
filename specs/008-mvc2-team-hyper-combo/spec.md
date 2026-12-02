# Feature Specification: 3-Character Simultaneous Team Hyper Combo (MvC2 Style)

- **Spec ID**: `008-mvc2-team-hyper-combo`
- **Status**: Implemented (verified: 0-warning build, 100% ctest, 8-frame rollback < 16.77 ms; partners + virtual 3rd fighter rendering fixed live)
- **Related Specs**: [007-mvc2-3v3-assists](file:///home/vagnarok/xmvsf/specs/007-mvc2-3v3-assists/spec.md), [001-core-architecture](file:///home/vagnarok/xmvsf/specs/001-core-architecture/spec.md)

---

## 1. Goal & User Story

In `3V3 MVC2` Team Mode, players must be able to unleash a **Marvel vs. Capcom 2-style Team Hyper Combo**, bringing **all living teammates onto the screen simultaneously** (up to 3 fighters at once per side) to fire synchronized Hyper Combos without forcing a Point character swap at the end.

---

## 2. Functional Requirements

### FR-01: Dynamic Input & Meter Validation (`CheckTeamHyperCombo`)
- Triggered in `3V3 MVC2` live combat (`game_mode == 0x08 && round_state == 0x08`) via **`LB + LT` pressed together** (`assist1 && assist2`) — keyboard P1 `Q+E`, P2 `Num0+Num.`.
  - `HP + HK` is **reserved for Capcom's native Tag-In swap** and must never trigger a Team Hyper (regression from live playtesting).
- Preconditions: Point is alive, grounded, not in hitstun/hurt, no Assist or Team Hyper is currently active for the team, at least **2 living team members**, and `super_level >= 2`.
- **Dynamic MvC2 Bar & Participant Rule**:
  - `living_count == 3 && meter >= 3` → consumes **3 Super Stocks** and launches **3 fighters** (`Point` + `A1` + `A2`).
  - Otherwise (`living_count >= 2 && meter >= 2`) → consumes **2 Super Stocks** and launches **2 fighters** (`Point` + first living reserve).

### FR-02: Staggered Positioning & Safe Hyper Combo Table (`0x011EDE`)
- Partners spawn immediately into combat positions behind Point during the Super Flash (no long screen-edge run-in):
  - **Fighter 1 (Point, `0xFF4000` / `0xFF4400`)**: current `pos_x`.
  - **Fighter 2 (Partner 1, `0xFF4800` / `0xFF4C00`)**: `pos_x - 35 * facing_dir`.
  - **Fighter 3 (Partner 2, Virtual Slot `0xFE0000` / `0xFE0400`)**: `pos_x - 70 * facing_dir`.
- Uses Capcom's ROM-verified non-throw Variable Combination Hyper table (`0x011EDE`, `sub_011EB0`) for all 19 characters (e.g., Ryu Shinku Hadoken, Cyclops Mega Optic Blast, Zangief `$D6 = 0x10` Spinning Lariat Hyper, Ken `$D6 = 0x0C` Shoryureppa, Akuma `$D6 = 0x1A` Messatsu Gohado) so camera-locking command throws never trigger during simultaneous Hypers.

### FR-03: Virtual 3rd Fighter Hardware Slot & Independent CRAM Palettes
- Extend `hal::MemoryBus` with `2 KB` (`0x800` bytes) of deterministic 24-bit addressable fighter RAM at **`0xFE0000..0xFE07FF`**:
  - `0xFE0000..0xFE03FF`: P1 Partner 2 (`$48 = 12`, `$4A = 0xFF`, dedicated CRAM OBJ palettes `24..26` at `0x914300`).
  - `0xFE0400..0xFE07FF`: P2 Partner 2 (`$48 = 15`, `$4A = 0xFF`, dedicated CRAM OBJ palettes `27..29` at `0x914360`).
- Tick (`sub_00C0B6`) and draw (`sub_004058` + `sub_003F4E`) virtual Partner 2 cleanly inside the native C++20 frame loop via zero-overhead `M68kContext` hooks (`0x00BFA8` and `0x01EB50`/`0x01EC1E`), with **zero modifications to `recomp_out/`**.

### FR-04: Super Flash Synchronization, 3-Strip Portrait Overlay & Startup Immunity
- Point triggers Capcom's native Super Flash freeze & SFX while Partner 1 & Partner 2 use `$259 = 0x0C` (no duplicate freeze or extra meter drain) and startup invulnerability (`$106 = 28f`) so stray projectiles cannot interrupt them before their Hypers fire.
- During the ~42-frame Super Flash, render **stacked MvC2-style horizontal portrait banners** (2 or 3 strips matching exact participants) with speed-lines, character names, team color accent, and `"TEAM HYPER COMBO x3!"` / `"x2!"` callout.

### FR-05: Exit Without Swapping Active Point (MvC2 Rule)
- Unlike vanilla XMVSF Variable Combination, Team Hyper Combo **never swaps Point out**:
  - `M68kContext::mvc2_assist_shield_mask` blocks `sub_011C40` from calling `sub_010250`.
  - Partner 1 (`0xFF4800`/`0xFF4C00`) and Partner 2 (`0xFE0000`/`0xFE0400`) leap cleanly off-screen once their Hyper animations finish, leaving the original Point fighter in control.

### FR-06: Team Hyper Damage Scaling (`0.45x`) & Hitstun Decay
- While `team_hyper_active != 0`, intercept raw HP loss on the opponent each frame and refund `55%` of the delta (`effective damage = 0.45x`), plus progressive hitstun decay on `$D5(opp)` after 8+ hits, targeting a rewarding ~50%–65% HP payout instead of trivial 100% Touch of Death.

### FR-07: GGPO Rollback Determinism
- `MemoryBus::ext_fighter_ram_` (`2048` bytes) is serialized inside `hal::SaveState`, and all new `Mvc2TeamSystem::TeamState` fields are hashed into `net::compute_full_state_crc32()`, preserving 100% bit-exact 8-frame rollback `< 16.77 ms`.
