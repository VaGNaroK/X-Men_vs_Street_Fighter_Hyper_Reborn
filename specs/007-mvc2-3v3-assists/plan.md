# Technical Implementation Plan: 3v3 Team Mode with MvC2-Style Assists

- **Spec ID**: `007-mvc2-3v3-assists`
- **Corresponding Spec**: [spec.md](file:///home/vagnarok/xmvsf/specs/007-mvc2-3v3-assists/spec.md)
- **Architectural Approach**: **Virtualized 6-Fighter Bank over 4 Active CPS-2 Hardware Slots + C++20 Assist FSM & Collision Hook**

---

## 1. Key Architectural Decision: Why Slot Virtualization Beats Rewriting `recomp_out/`

### Verified Facts from `recomp_out/` & HAL
1. Capcom's recompiled M68k code hardcodes 4 fighter structs (`0x400` bytes each) in 64 KB Work RAM (`A5 = 0xFF8000`):
   - `0xFF4000` (`-$4000(A5)`): P1 Slot A (OBJ palettes `12..14`)
   - `0xFF4400` (`-$3C00(A5)`): P2 Slot A (OBJ palettes `15..17`)
   - `0xFF4800` (`-$3800(A5)`): P1 Slot B (OBJ palettes `18..20`)
   - `0xFF4C00` (`-$3400(A5)`): P2 Slot B (OBJ palettes `21..23`)
2. During Tag-In and *Variable Combination* (Double Team Super), Capcom's native M68k engine **already updates, animates, and renders all 4 slots simultaneously** (`$220(A6) == 0` on both Point and Partner) while disabling same-team pushbox!
3. In MvC2 3v3 rules, **at most 4 fighters are ever on screen simultaneously** (2 Points + 2 Assists — each team can only have 1 Assist active at a time).
4. Our `PpuRenderer` (`src/hal/ppu_renderer.cpp`) **already has no scanline sprite limit** (draws all 1,024 OBJ entries cleanly) and `live_pal` has `256` palettes (`4096` RGBA colors), with palettes `240..255` completely free.

### Chosen Architecture (Clean-Room, Zero `recomp_out/` Forks)
Instead of manually patching ~120+ hardcoded `LEA -$4000(A5)`..`-$3400(A5)` instructions inside generated `recomp_out/` (which breaks regeneration from `xmvsf_recomp`), we build **`Mvc2TeamSystem`** (`include/xmvsf/hal/mvc2_team_system.hpp`, `src/hal/mvc2_team_system.cpp`) as a deterministic C++20 coordinator that **multiplexes 6 persistent `TeamMember` structs onto the 4 native CPS-2 hardware slots**:

```text
  P1 Team (3 Members)                         CPS-2 Active Hardware Slots (max 4 on-screen)
  +------------------+                        +-------------------------------------------+
  | [0] Point        | <--- live 1:1 -------> | 0xFF4000 (P1 Point Slot,  OBJ Pal 12..14) |
  | [1] Assist 1     | <--- live or bank ---> | 0xFF4800 (P1 Assist Slot, OBJ Pal 18..20) |
  | [2] Assist 2     | <--- ReserveBank ----> | (Swapped into 0xFF4800 in 0f when called) |
  +------------------+                        +-------------------------------------------+
                                                       ^  Full 2x2 Collision Matrix  ^
  P2 Team (3 Members)                                  v  (Happy Birthday Enabled!)  v
  +------------------+                        +-------------------------------------------+
  | [0] Point        | <--- live 1:1 -------> | 0xFF4400 (P2 Point Slot,  OBJ Pal 15..17) |
  | [1] Assist 1     | <--- live or bank ---> | 0xFF4C00 (P2 Assist Slot, OBJ Pal 21..23) |
  | [2] Assist 2     | <--- ReserveBank ----> | (Swapped into 0xFF4C00 in 0f when called) |
  +------------------+                        +-------------------------------------------+
```

**Why this architecture wins:**
- **Zero edits to generated `recomp_out/`** — `xmvsf_recomp` remains 100% clean-room and regenerable.
- **100% authentic Capcom character moves, projectiles, animations, hitboxes, and QSound voices** for all 6 fighters (including Shadow `0x20` and Zero Chun-Li `0x24`!).
- **Small, fixed-size POD `Snapshot`** (`~7 KB` added to `FullMachineState`) preserving `< 16.77 ms` GGPO rollback.

---

## 2. Subsystem-by-Subsystem Technical Design

### 2.1 Virtual Slot Multiplexer (`swap_reserve_into_partner_slot`)
When Team `T` calls a reserve member `m` that is not currently resident in Partner Hardware Slot (`0xFF4800` for P1, `0xFF4C00` for P2):
1. Only allowed when the Partner Hardware Slot is `CHAR_INACTIVE` (`$220 == 1`).
2. Save the outgoing reserve's 1024-byte Work RAM image (`0xFF4800..0xFF4BFF` or `0xFF4C00..0xFF4FFF`) and `3 × 16` CRAM palette (`0x914000 + pal_base`) back into its `TeamMember` bank.
3. Restore incoming member `m`'s 1024-byte Work RAM image (or initialize via Capcom's `sub_00FD94` + `sub_00FEB2` on first entry in the round, preserving `green_hp` and `red_hp`), upload its `3 × 16` CRAM palette to the slot's OBJ palette block (`18..20` or `21..23`), and sync partner pointer `$224(A6)` on Point.
4. Preserve red-HP passive recovery on the benched 3rd member (`+1 HP / 8 frames` up to `red_hp`, matching XMVSF's native tagged-out recovery rate).

### 2.2 Assist State Machine & Move Table (`AssistTable`)
Create a deterministic lookup table mapping every XMVSF character ID (`$52`, `0x00..0x24`) to a signature Assist Move descriptor:
- `u8 action_id` / special move state ID (e.g., Ryu = Hadouken, Cyclops = Optic Blast, Wolverine = Tornado Claw, Chun-Li / Zero Chun-Li = Kikoken, Charlie / Shadow = Sonic Boom, Akuma = Gohadouken, Magneto = Magnetic Blast, etc.)
- `i16 spawn_offset_x` (typically `-48 px` behind Point, facing Point's direction `$A3`)
- `u8 startup_frames`, `u8 active_frames`, `u8 exit_frames`

**State Transitions per Frame:**
1. **`CHAR_INACTIVE` → `CHAR_ASSIST_ENTER`**:
   - Triggered on `assist1` or `assist2` tap when `active_assist_index == 0xFF`, target member is alive (`green_hp > 0`), `cooldown == 0`, and Point is not in KO/Super Freeze.
   - Multiplexes target into Partner Slot, sets `$220 = 0` (active), spawns at camera edge / `point_x - 48 * dir`, sets `$A3 = point_facing`, triggers dash/jump-in animation.
2. **`CHAR_ASSIST_ENTER` → `CHAR_ASSIST_ATTACK`**:
   - Once Assist lands at target offset, injects the character's signature Assist Move state/action into the Partner Slot so Capcom's own M68k move code drives the animation, hitbox, sound, and projectile!
3. **`CHAR_ASSIST_ATTACK` → `CHAR_ASSIST_EXIT`**:
   - Once the assist move animation completes (or max active frames elapse), sets exit invulnerability, plays backward super-jump exit velocity, and returns to `CHAR_INACTIVE` (`$220 = 1`) upon leaving viewport bounds.
4. **`CHAR_ASSIST_ENTER` / `CHAR_ASSIST_ATTACK` → `CHAR_ASSIST_HIT` (Interruption Rule)**:
   - Monitored in `post_frame()`: if Partner Slot took damage (`cur_hp < pre_hp`) or entered hitstun (`$D5 != 0 || $6 == 8 || $6 == 0xC`):
     - Transition to `CHAR_ASSIST_HIT`, strip exit invulnerability, apply **`+35%` extra Assist Punish damage** (`1.35x` total) to `$210(A6)`, double cooldown (`+120f`).
     - Stay in `CHAR_ASSIST_HIT` through full juggle/hitstun/knockdown (`$D5 != 0 || $A4 == 4 || $A4 == 6`).
     - If `green_hp == 0`, transition to `CHAR_KO` (Dead Assist!).
     - Otherwise, once grounded & recovered (`$D5 == 0 && $A4 == 0`), immediately transition to `CHAR_ASSIST_EXIT`.

### 2.3 Collision Matrix Extension (Happy Birthdays & Pushbox Exclusion)
In *XMVSF*, Capcom's combat loop (`sub_014C34` / hit-collision pass) compares active attacker hitboxes against the fighter pointed to by `$B0(A6)` (opponent pointer).
- **Hook Point in `HybridRunner` (`include/xmvsf/m68k/hybrid_runner.hpp`)**:
  - Register a lightweight, zero-overhead optional M68k PC hook (`on_pc_hook` or direct C++ pre/post collision pass wrapper around Capcom's hitbox-vs-hurtbox function, verified via `recomp_out/` during Phase 2!).
  - When an opponent's Assist is active (`CHAR_ASSIST_ENTER`, `CHAR_ASSIST_ATTACK`, or `CHAR_ASSIST_HIT`):
    1. Run Capcom's native hitbox-vs-hurtbox check against Opponent Point (`$B0 = opp_point`).
    2. Run a **second pass** with `$B0 = opp_assist` so the SAME attack/projectile hitbox can simultaneously strike **both** Opponent Point and Opponent Assist on the exact same frame (**true Happy Birthday!**).
    3. Likewise, when an Assist executes its attack (`CHAR_ASSIST_ATTACK`), check its hitboxes against **both** Opponent Point and Opponent Assist.
- **Pushbox Exclusion**:
  - Capcom's pushbox solver (`sub_0125D6` / body-push check) only runs between `Point P1` and `Point P2` (teammates never push each other); we verify and enforce that Assist slots keep their pushbox disabled against their own Point fighter.

### 2.4 Manual Tag-In & 3-Member KO Interception
- **Manual Tag-In**:
  - Holding `Assist 1` or `Assist 2` for `18 frames` (or pressing `Assist 1 + Assist 2`? No: Hold `Assist 1` = Tag to Reserve 1, Hold `Assist 2` = Tag to Reserve 2!) while Point is idle/walking and Partner Slot is `CHAR_INACTIVE`:
    1. Multiplex requested reserve into Partner Slot.
    2. Trigger Capcom's native Tag-In flag/command on Point (`HP+HK` virtual pulse or direct tag-request bit in fighter struct, verified in `recomp_out/`).
    3. Update `point_index` once Point completes Tag-Out and Reserve becomes active Point.
- **KO Auto-Promotion (3-Member Round Continuity)**:
  - Monitor `green_hp` (`$210`) of active Point.
  - When Point reaches `0` HP (`CHAR_KO`):
    - Count remaining living members (`members[0..2]` with `green_hp > 0`).
    - **If 2 living members remain** (1st KO of the team):
      - Immediately multiplex the next living member into the Partner Slot (if not already resident) so Capcom's native 2v2 KO-swap logic seamlessly brings in Member #2!
      - Clear the dead Member #1 out of the hardware slot into `ReserveFighterBank` as `CHAR_KO` once it exits, and preload Member #3 into the Partner Slot!
    - **If 1 living member remains** (2nd KO of the team):
      - Member #3 is ALREADY preloaded in the Partner Slot — Capcom's native KO-swap brings in Member #3!
    - **If 0 living members remain** (3rd KO of the team):
      - Allow Capcom's native round-end KO sequence to finish normally!
  - *(This reuses 100% of Capcom's native KO slow-mo, announcer voice, camera pan, and arena entry animation!!)*

### 2.5 3-Pick Character Select & Stacked 3v3 HUD
- **Character Select (`3-Pick` Flow)**:
  - Extend the same clean cursor/phase interception proven in `SecretRoster`:
    - When `game_mode == 0x0004` (Char Select) and a player locks Pick #1 and Pick #2, intercept completion (`$10(A6)` done bit) for one extra pick cycle to capture **Pick #3** (`members[2].char_id`), draw the 3-character team bar overlay (`1:POINT  2:AST1  3:AST2`), then release `$10(A6)` so the match begins cleanly!
- **Stacked 3v3 HUD & Expanded Palettes**:
  - Suppress the native 2-bar top HUD OBJ/Scroll1 region using `ObjSuppressRegion` (or clean overlay masking in `PpuRenderer`) while keeping the native Round Timer (`99`) centered!
  - Render the MvC2-style 3v3 HUD in `Mvc2TeamSystem::render_overlay_rgba()` (or native tile/sprite pass using free palettes `240..247`):
    - Large primary life bar (green + red recoverable) + character portrait for `CHAR_POINT`.
    - Two sleek smaller life bars below for `ASSIST 1` and `ASSIST 2` with mini portrait badges, assist cooldown fill gauges, and darkened `K.O.` badges when defeated.
  - Because `PpuRenderer` has **no per-scanline sprite cap** and `live_pal` has `256` palettes, all 4 on-screen fighters + projectiles + 6 HUD portraits render simultaneously with zero flickering or palette corruption.

---

## 3. Phased Rollout & Risk Mitigation

| Phase | Scope | Verification Gate |
|---|---|---|
| **Phase 1: Foundations & Controls** | `Mvc2TeamSystem` skeleton, `TeamMember[3]` model, `assist1`/`assist2` inputs in `InputManager` + `FrameInput` bits `12..13`, Pause Menu `TEAM MODE` toggle, `FullMachineState` serialization. | `cmake --build build` (0 warnings), `ctest`, `xmvsf_rollback_bench` bit-exact. |
| **Phase 2: 3-Pick Select & 3-Member KO Swap** | 3-character selection loop (compatible with `SecretRoster`), `ReserveFighterBank` 0-frame slot multiplexer, 3-member KO auto-promotion (match ends only on 3rd KO), stacked 3-bar HUD. | Playtest full 3v3 match to 3rd KO; verify all 6 palettes & portraits render cleanly. |
| **Phase 3: Assist FSM & Move Table** | `CHAR_ASSIST_ENTER` / `ATTACK` / `EXIT` state machine, per-character signature Assist Move table (all 17+2 characters), Assist 1 / Assist 2 tap calls, cooldown bars, same-team pushbox exclusion. | Unit tests for FSM & cooldowns; live test calling Assist 1 & Assist 2 mid-combat. |
| **Phase 4: Happy Birthdays & `CHAR_ASSIST_HIT`** | Dual-target collision hook (`Point` + `Assist`), `CHAR_ASSIST_HIT` interruption with `1.35x` punish damage, knockdown → standup → `CHAR_ASSIST_EXIT`, Dead Assist KO handling. | Dedicated collision & Happy Birthday unit tests + live Training Mode stress test (4 fighters + Hyper Combos). |
| **Phase 5: Manual Tag-In & Polish** | Hold `Assist 1` / `Assist 2` manual Tag-In, SF3 Parry vs. Opponent Assists, Training Mode 3-member infinite HP support, rollback latency audit (`< 16.77 ms`). | Full regression suite (`ctest` + `xmvsf_rollback_bench` + live playtest). |

---

## 4. Risks & Mitigations
- **Risk 1: First-time Character Initialization Mid-Match (3rd Member VRAM/Palette/Pointers)**
  - *Mitigation*: Pre-initialize Member #3's struct image (`0x400` bytes) and `3 × 16` CRAM palette during the **Pre-Round Intro** (`round_state < 0x08`) by briefly running Capcom's native `sub_00FD94`/`sub_00FEB2` into the Partner Slot and snapshotting it into `ReserveFighterBank` before Round 1 begins! That guarantees **zero mid-match init glitches or missing palettes**.
- **Risk 2: Projectile Ownership when Assist Exits (`CHAR_ASSIST_EXIT`)**
  - *Mitigation*: Verify projectile entity parent pointer (`$B0`/`$B4`) in `recomp_out/` so projectiles fired by an Assist stay alive even if the Assist exits and the Partner Slot is later swapped to the other reserve.
- **Risk 3: Rollback Budget (`< 16.77 ms` for 8 frames)**
  - *Mitigation*: Keep `Mvc2TeamSystem::Snapshot` compact POD (`~7 KB` total, `memcpy`-fast `< 0.05 ms` overhead) so total `FullMachineState` stays `~297 KB` and 8-frame rollback remains `~12.5 ms < 16.77 ms`.
