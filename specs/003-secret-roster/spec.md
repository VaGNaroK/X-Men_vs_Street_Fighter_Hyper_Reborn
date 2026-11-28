# Feature Specification: Playable Secret Roster (Shadow & Zero Chun-Li)

- **Spec ID**: `003-secret-roster`
- **Status**: `Implemented`
- **Primary Files**:
  - `include/xmvsf/hal/secret_roster.hpp`, `src/hal/secret_roster.cpp`
  - `include/xmvsf/hal/ppu_renderer.hpp`, `src/hal/ppu_renderer.cpp`

---

## 1. Overview & Goal
Expose Capcom's hidden *X-Men vs. Street Fighter* secret characters — **Shadow** (`0x20` Charlie variant with Shadow/Psycho aesthetic) and **Zero Chun-Li** (`0x24`, Street Fighter Alpha costume) — directly on the Character Select screen flanking Akuma using authentic Capcom CPS-2 sprites, paired with an optional `SECRET BOOST` combat mode.

## 2. CPS-2 Memory & Hardware Contract
- **Game Mode (`0xFF5104`)**: `0x04` = Character Select, `0x08` = Live Battle.
- **Select Screen Struct (`0xFF5140`, `A6`)**: `+0x04` subphase, `+0x06` loop state, `+0x10` completion mask, `+0x40`/`+0x60` P1/P2 cursor structs.
- **Fighter Structs (`0xFF4000` P1 Point, `0xFF4400` P2 Point, `0xFF4800` P1 Partner, `0xFF4C00` P2 Partner)**:
  - `+0x0C`: X position (`16.16` fixed-point)
  - `+0x3E`: Animation frame timer
  - `+0x52`: Doubled Character ID (`0x1E` Akuma, `0x20` Charlie/Shadow, `0x24` Zero Chun-Li)
  - `+0x210`: Real green HP (`0..144`)
  - `+0x21A`: Red recoverable HP cap (`0..144`)
  - `+0x220`: Tagged-out flag
- **Native CPS-2 OBJ Sprites Used on Select Screen**:
  - Frame tiles: `0x1B9AF` / `0x1B9BF` (`pal=3`)
  - Left box (**Zero Chun-Li**): `0x1BA5C` (`3x2`, `pal=20`)
  - Center box (Akuma): `0x1BA7D` (`3x2`, `pal=26`)
  - Right box (**Shadow**): `0x1BA50` (`4x2`, `pal=11`, remapped to high palette slots `248..251` for Shadow obsidian/Psycho-blue look)
  - Official `1P`/`2P` cursors: `0x1BB9A` / `0x1BB9D` (`pal=27`)

## 3. Functional Requirements
- **FR-001 (Select Screen UI)**: Render the Zero Chun-Li (left) and Shadow (right) secret slots beside Akuma using native CPS-2 OBJ tiles and palettes without corrupting Scroll 2 portrait palettes (e.g., Wolverine's portrait).
- **FR-002 (Cursor Navigation & Suppression)**: Allow P1 and P2 to navigate seamlessly between the lower grid, Akuma, Zero Chun-Li, and Shadow, while using `ObjSuppressRegion` to hide the duplicate lower-grid cursor when hovering a secret slot.
- **FR-003 (Shadow Visual Identity)**: Apply real-time OBJ CRAM palette override (`apply_shadow_fighter_slot`) to render Shadow with obsidian silhouette, glowing eyes, and Psycho-blue energy effects during combat.
- **FR-004 (`SECRET BOOST` Combat Tuning)**: When enabled (via Pause Menu / `secret_boost=1`):
  - **Shadow (`0x20`)**: `+30%` horizontal movement speed (`$0C`), `+33%` attack animation cadence (`$3E`), `+30%` bonus damage applied to opponent's real green HP (`$210`) for normals, specials, and supers.
  - **Zero Chun-Li (`0x24`)**: `+25%` movement speed (`$0C`), `+25%` attack animation cadence (`$3E`), `+25%` bonus damage on opponent's real green HP (`$210`) plus smooth tag-out red-HP recovery.
- **FR-005 (Safe Damage Delta)**: Clamp single-frame HP delta detection (`<= 60` HP) so round transitions, KO resets, or tag swaps never trigger false bonus damage.

## 4. Determinism & Rollback Contract
- `SecretRoster::Snapshot` is embedded in `FullMachineState` (`save_state` / `load_state`), preserving selection state, active secret slots, previous-frame HP trackers, and fractional speed accumulators across rollbacks.

## 5. Verification & Acceptance Criteria
- Both P1 and P2 can select Zero Chun-Li and Shadow cleanly in Versus, Arcade, and Tag matches without duplicate cursors or corrupted portraits.
- Normal punches, kicks, specials, and supers all reflect the exact bonus green HP (`$210`) damage when `SECRET BOOST` is active.
- `ctest` and `xmvsf_rollback_bench` pass 100% bit-exact with 0 warnings.
