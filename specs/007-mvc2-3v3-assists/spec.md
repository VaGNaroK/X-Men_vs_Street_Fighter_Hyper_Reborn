# Feature Specification: 3v3 Team Mode with MvC2-Style Assists

- **Spec ID**: `007-mvc2-3v3-assists`
- **Status**: `Implemented`
- **Mode Toggle**: Pause Menu `TEAM MODE` (`< 2V2 ARCADE >` / `< 3V3 MVC2 >`, persisted as `team_mode=2v2|3v3` in `extracted/xmvsf_config.ini`)

---

## 1. Overview & Goal
Expand *X-Men vs. Street Fighter* from its native 2v2 Tag system into an optional **3v3 Team Battle with Marvel vs. Capcom 2-style Assists**, featuring 3 selectable characters per team (including `SecretRoster` Shadow & Zero Chun-Li), up to 4 simultaneous fighters on screen (2 Points + 2 Assists), full **Happy Birthday** multi-hit collisions, **Assist Hit** vulnerability/punish rules, Manual Tag-In to either reserve, KO auto-promotion until all 3 team members are defeated, a stacked 3-bar HUD, and 100% bit-exact GGPO Rollback compatibility.

---

## 2. Core Data Model & State Machine

### 2.1 Team Structure (`TeamState[2]`)
Each side owns 3 persistent team members (`TeamMember members[3]`):
- `u16 char_id` (doubled XMVSF ID `$52`, including `0x20` Shadow & `0x24` Zero Chun-Li)
- `u8 palette_variant` (P1/P2/alternate color index)
- `u8 assist_move_id` (signature assist attack selected per character, e.g., Projectile / Anti-Air / Rush)
- `u16 green_hp` (`0..144`), `u16 red_hp` (`0..144`)
- `FighterRoleState state`:
  - `CHAR_INACTIVE` (off-screen reserve; regenerating red HP slowly when benched)
  - `CHAR_POINT` (primary player-controlled fighter)
  - `CHAR_ASSIST_ENTER` (jumping/dashing into arena behind/beside Point, brief entry phase)
  - `CHAR_ASSIST_ATTACK` (executing signature assist move; vulnerable hurtbox active)
  - `CHAR_ASSIST_HIT` (interrupted by opponent; takes `1.35x` assist damage, loses exit invulnerability, recovers from knockdown → transitions automatically to `CHAR_ASSIST_EXIT`)
  - `CHAR_ASSIST_EXIT` (leaping out of arena; returns to `CHAR_INACTIVE` upon leaving viewport)
  - `CHAR_TAG_OUT` / `CHAR_TAG_IN` (manual or KO swap transition)
  - `CHAR_KO` (defeated: `green_hp == 0`, cannot be called or tagged in)
- `u16 assist_cooldown` (frames before this member can be called again; doubled after `CHAR_ASSIST_HIT`)
- `std::array<u8, 0x400> saved_struct_ram` (complete 1024-byte CPS-2 fighter struct snapshot when off-screen)
- `std::array<u16, 48> saved_cram_palette` (`3 × 16` CPS-2 CRAM palette words cached per fighter)
- Team pointers: `u8 point_index` (`0..2`), `u8 active_assist_index` (`0..2` or `0xFF`)

### 2.2 Controls & Input Mapping
- Extend `PlayerInput` with `bool assist1` and `bool assist2`, packed into spare bits `12` and `13` of `net::FrameInput` (`u16 p1_bits`, `u16 p2_bits` — zero wire-size increase!).
- **Gamepad (when `3v3` active)**: `LB` = **Assist 1**, `LT` = **Assist 2** (Tap = Call Assist; Hold `18f` or `LP+LK` / `MP+MK` = Manual Tag-In).
- **Keyboard**: P1 `Q` = Assist 1, `E` = Assist 2; P2 `Numpad 0` = Assist 1, `Numpad .` = Assist 2.

---

## 3. Functional Requirements

### 3.1 3-Character Select Flow
- **FR-001**: In `3v3` mode, each player picks **3 distinct characters** (`Pick 1 → Pick 2 → Pick 3`) before transitioning to the Vs. screen and live match, seamlessly supporting `SecretRoster` (Zero Chun-Li & Shadow).
- **FR-002**: Render a compact 3-slot team strip per player showing locked picks (`POINT`, `ASSIST 1`, `ASSIST 2`).

### 3.2 Active Entity Pool & Physics Update
- **FR-003**: Up to **4 fighters active simultaneously** (`P1 Point`, `P1 Assist`, `P2 Point`, `P2 Assist`). Every non-`CHAR_INACTIVE` entity executes full physics, animation, projectile spawning, and state transitions each frame.
- **FR-004**: Calling **Assist 1** summons the first living reserve (`(point + 1) % 3`, skipping KO'd members); **Assist 2** summons the second living reserve (`(point + 2) % 3`). Only one assist per team may be on screen at a time.

### 3.3 Collision Matrix (Happy Birthdays & Pushbox Rules)
- **FR-005 (Attack Hitboxes vs. Hurtboxes)**: Every active attack or projectile from Team `T` checks hurtboxes against **both** Opponent Point **and** Opponent Active Assist (`Point ↔ Point`, `Point ↔ Assist`, `Assist ↔ Point`, `Assist ↔ Assist`), enabling authentic **Happy Birthday** double-hit combos.
  - **Implementation note**: Capcom registers each hit against the attacker's `$B0(A6)` target only (verified in `recomp_out` `sub_015482` / `sub_07CB54`), so `hal::mirror_pending_hits_to_assists()` mirrors the pending-hit record (`$87` id, `$88` attacker, `$80` hit reaction) from the Point onto the team's live Assist right before the native damage pass (`JSR $0007C600`, return `0x00A50A`, hooked in `M68kContext::push32`). Capcom's own `sub_07C664` → `sub_07C780`/`sub_07C79E` → `sub_014BA4` then resolves the same attack on both fighters in the same frame with native damage, hitstun, knockdown and impact SFX (zero `recomp_out/` edits). The record lives exactly 1 frame in the real ROM and is only mirrored when the Assist is on screen, not invulnerable, within strike range and not already carrying its own hit.
- **FR-006 (Pushbox Exclusion)**: Physical body pushbox collision is **strictly disabled** between a Point fighter and their own team's Assist so teammates never push each other out of bounds or corrupt corner spacing.

### 3.4 Assist Interruption (`CHAR_ASSIST_HIT`)
- **FR-007**: If an Assist's hurtbox is struck during `CHAR_ASSIST_ENTER` or `CHAR_ASSIST_ATTACK`, it immediately enters `CHAR_ASSIST_HIT`:
  - Loses exit invulnerability and enters normal hitstun/juggle/knockdown physics.
  - Takes **`1.35x` Assist Punish Damage** (classic Capcom MvC2 balancing rule).
  - Applies extended cooldown penalty (`+120f`) once it exits.
  - Once it touches ground and stands up (or if still alive after hitstun ends), automatically transitions to `CHAR_ASSIST_EXIT`.
  - If an Assist's HP reaches `0` during a Happy Birthday, it is permanently `CHAR_KO` ("Dead Assist" — classic MvC2 moment!).

### 3.5 Manual Tag-In & 3-Member KO Rules
- **FR-008 (Manual Tag-In)**: Holding `Assist 1` (`>= 18f`) or `Assist 2` (`>= 18f`) while Point is grounded and neutral triggers Tag-Out of current Point and promotes the chosen reserve to `CHAR_POINT` with the standard aerial entry attack.
- **FR-009 (KO Auto-Promotion)**: When `CHAR_POINT` reaches `0` HP:
  - Mark `members[point_index].state = CHAR_KO`.
  - If another team member has `green_hp > 0`, **suppress round end**, promote the next living slot to `CHAR_POINT`, load its struct/palette into the hardware slot, and spawn it with the standard arena entry animation.
  - Round ends **only** when all 3 members of a team have `green_hp == 0`.

### 3.6 Stacked 3v3 HUD & Expanded Render Budget
- **FR-010 (Stacked 3v3 HUD)**: Replace/overlay the native 2-bar top HUD with a crisp 3v3 layout per side:
  - 1 large life bar + portrait for `CHAR_POINT`
  - 2 compact stacked life bars + mini portraits underneath for `ASSIST 1` and `ASSIST 2` (showing green HP, red recoverable HP, cooldown bar, and grayed-out `KO` state)
- **FR-011 (Zero Sprite Scanline Limit & 6-Fighter Palette Buffer)**:
  - Keep `PpuRenderer`'s unlimited-per-scanline OBJ rendering (no CPS-2 scanline dropout with 4 fighters + projectiles + beams).
  - Maintain a 6-character dynamic palette table in RAM (active 4 fighters mapped to CPS-2 OBJ palettes `12..23`, benched reserves cached in `ReserveFighterBank`, and all 6 HUD portraits rendered using free high palettes `240..247` in `live_pal[4096]`).

---

## 4. Determinism & Compatibility Contract
- `Mvc2TeamSystem::Snapshot` (all 6 `TeamMember` states, virtualized fighter struct banks, cooldowns, and HUD state) MUST reside inside `net::FullMachineState` and enter `compute_full_state_crc32()`.
- 8-frame rollback resimulation MUST stay `< 16.77 ms` @ `59.64 Hz`.
- When `team_mode == 2v2`, zero overhead and 100% pure arcade *XMVSF* behavior.
- Compatible with `SecretRoster`, `ParrySystem` (Parry works against opponent Assists too!), and `TrainingSystem` (all 3 P2 members immortal in Training Mode!).
  - `ParrySystem::post_frame` resolves the real attacker (`find_attacking_slot()` via `$B0`/`$A0`), so parrying an opponent Assist freezes the Assist for `16f` (defender `12f`, `+14` meter, zero damage).
  - `TrainingSystem::bind_team_system()` refills all off-screen `TeamMember` reserves to `144` and tracks Assist damage in `p2_combo_dmg` while keeping every P2 member above the anti-KO floor.
