# Architecture Plan: 3-Character Simultaneous Team Hyper Combo (008)

## 1. Virtual 3rd Fighter Slot (`0xFE0000` / `0xFE0400`)
- Add `kExtFighterRamBytes = 0x0800u` (`2048` bytes) to `hal::MemoryBus` and `hal::SaveState` (`include/xmvsf/hal/memory_bus.hpp`, `src/hal/memory_bus.cpp`), mapped at `0xFE0000..0xFE07FF` (read8/16/32, write8/16/32).
- `0xFE0000` = P1 Partner 2, `0xFE0400` = P2 Partner 2.
- Dedicated CRAM OBJ palette blocks (verified in `sub_0100E2`):
  - P1 Partner 2: `$48 = 12` (`0x0C`), `$4A = 0xFF`, CRAM `0x914300` (OBJ palettes `24..26`).
  - P2 Partner 2: `$48 = 15` (`0x0F`), `$4A = 0xFF`, CRAM `0x914360` (OBJ palettes `27..29`).

## 2. Native C++20 Tick & Draw Hooks (Zero `recomp_out/` Edits)
- Add `u8 mvc2_team_hyper_p2_mask = 0u` and `std::function<void(M68kContext&, bool is_draw)> on_mvc2_partner2_hook` to `m68k::M68kContext`:
  - Triggered at `push32(0x00BFA8u)` (immediately after `sub_00BE86` finishes ticking all 4 standard fighter slots `0xFF4000..0xFF4C00`) → invokes `sub_00C0B6` (`0x00C0B6`) for active virtual Partner 2 slots (`0xFE0000` / `0xFE0400`).
  - Triggered at `rts()` returning to `0x01EB50u` or `0x01EC1Eu` (immediately after `sub_00C010` submits all 4 standard fighters' sprites) → invokes `sub_004058` (`0x004058`) and `sub_003F4E` (`0x003F4E`) for active virtual Partner 2 slots.
- Protected by a non-reentrant guard (`bool in_mvc2_p2_hook_`) and full register save/restore (`d[0..7], a[0..7], pc, sr`) so nested M68k calls cannot corrupt CPU state or recurse.

## 3. Team Hyper State Machine (`Mvc2TeamSystem`)
- `kTeamHyperMoveTable[19]`: populated from Capcom's verified `0x011EDE` (`sub_011EB0`) table (Ken = `$D6=0x0C`, Zangief = `$D6=0x10`, Ryu = `$D6=0x0A`, Cyclops = `$D6=0x04`, etc.).
- `CheckTeamHyperCombo` in `handle_battle_inputs_pre()`:
  - Detects `LB + LT` chord OR `HP + HK` when `meter >= 2` and `living_count >= 2`.
  - Computes `participants = (living >= 3 && meter >= 3) ? 3 : 2`, deducts `participants` stocks cleanly (accounting for Point's 1-stock deduction in `sub_01140C`).
  - Spawns Point (`X`), Partner 1 (`0xFF4800`/`0xFF4C00`, `X - 35*dir`), and if `participants == 3`, Partner 2 (`0xFE0000`/`0xFE0400`, `X - 70*dir`) with `$259 = 0x0C` and `$106 = 28u`.
- `update_team_hyper_post()`:
  - Applies `0.45x` damage scaling (`refund = (delta * 55 + 50) / 100`) and progressive hitstun decay on opponent `$D5` after 8 hits.
  - Tracks independent completion & leap-out exit of Partner 1 and Partner 2 while keeping Point active (`mvc2_assist_shield_mask` active until both partners finish exiting).

## 4. 3-Strip MvC2 Super Flash Overlay
- During `team_hyper_flash_timer > 0` (~42 frames), `Mvc2TeamSystem::render_overlay_rgba()` renders 2 or 3 stacked diagonal-accent MvC2 Super Flash strips across the upper/mid viewport with animated speed-lines, per-character color themes, character names, and `"TEAM HYPER COMBO x3!"` / `"x2!"` header.
