#include "xmvsf/hal/combo_breaker.hpp"

#include <algorithm>
#include <array>
#include <cmath>

#include "xmvsf/hal/arcade_text.hpp"
#include "xmvsf/hal/memory_bus.hpp"
#include "xmvsf/hal/xmvsf_ram_map.hpp"

namespace xmvsf::hal {

namespace {

// Verified CPS-2 Euro 961004 RAM & ROM addresses (docs/DESCOBERTAS_RUNTIME_961004.md)
constexpr std::array<u32, 2> kAddrPointBase   = {0x00FF4000u, 0x00FF4400u};
constexpr std::array<u32, 2> kAddrPartnerBase = {0x00FF4800u, 0x00FF4C00u};
constexpr std::array<u32, 2> kAddrHudHp       = {0x00FF5040u, 0x00FF5044u};
constexpr u32 kAddrSuperFreeze                = 0x00FF500Au;
constexpr u32 kAddrRoundState                 = 0x00FF5000u; // -$3000(A5): 0x08 = active live fight (after READY... FIGHT!)
constexpr u32 kAddrInGame                     = 0x00FF5100u; // -$2F00(A5): 0 = Attract/Intro/Title, 1 = active human game
constexpr u32 kAddrBattleHudOn                = 0x00FFFA9Cu;

constexpr u32 kRomAnimTable                   = 0x0008A918u;
constexpr u32 kRomLimit                       = 0x00380000u;

// Verified animation banks/indices (Spec 021, docs/DESCOBERTAS_RUNTIME_961004.md §13)
constexpr u32 kBankIdle                       = 0x0000u;
constexpr u32 kAnimIdle                       = 0x0000u;
constexpr u32 kBankJumpFall                   = 0x0002u; // Verified L_01279E: Jump/Fall bank
constexpr u32 kAnimNeutralFall                = 0x0012u; // Verified L_0127A0: Mid-Air Neutral Freefall!
constexpr u32 kBankGroundGuard                = 0x000Au;
constexpr u32 kAnimStandGuard                 = 0x0000u;
constexpr u32 kBankAirGuard                   = 0x000Cu;
constexpr u32 kAnimAirGuard                   = 0x0000u;
constexpr u32 kBankAdvGuard                   = 0x000Eu; // Verified L_00D060: 100% native 3P Advancing Guard bank!
constexpr u32 kAnimStandPush                  = 0x0000u; // Standing 3P Advancing Guard (28f)
constexpr u32 kAnimAirPush                    = 0x0004u; // Air 3P Advancing Guard (28f)
constexpr u32 kBankHitKnock                   = 0x001Cu;
constexpr u32 kAnimFlyBack                    = 0x0020u;
constexpr u32 kAnimWallFall                   = 0x0022u;
constexpr u32 kAnimKnockdown                  = 0x0034u;

// Verified fighter struct offsets
constexpr u32 kOffActive                      = 0x0000u;
constexpr u32 kOffControl                     = 0x0006u;
constexpr u32 kOffSubState                    = 0x0008u;
constexpr u32 kOffSubSubState                 = 0x000Au;
constexpr u32 kOffPosX                        = 0x000Cu;
constexpr u32 kOffPosY                        = 0x0010u;
constexpr u32 kOffVelX                        = 0x0014u;
constexpr u32 kOffAccX                        = 0x0018u;
constexpr u32 kOffVelY                        = 0x001Cu;
constexpr u32 kOffAccY                        = 0x0020u;
constexpr u32 kOffAnimCur                     = 0x0034u;
constexpr u32 kOffAnimNext                    = 0x0038u;
constexpr u32 kOffAnimFlags                   = 0x003Cu;
constexpr u32 kOffAnimTimer                   = 0x003Eu;
constexpr u32 kOffSpritePtr                   = 0x0040u;
constexpr u32 kOffSpriteFlip                  = 0x004Bu;
constexpr u32 kOffCharId2                     = 0x0052u;
constexpr u32 kOffAnimBank                    = 0x0060u;
constexpr u32 kOffAnimIdx                     = 0x0061u;
constexpr u32 kOffAnimMeta1                   = 0x0066u;
constexpr u32 kOffAttackBox0                  = 0x0070u;
constexpr u32 kOffAttackBox1                  = 0x0072u;
constexpr u32 kOffCanBeHit                    = 0x0083u;
constexpr u32 kOffHitstop                     = 0x0085u;
constexpr u32 kOffActionState                 = 0x00A0u;
constexpr u32 kOffActionSubFlag               = 0x00A2u;
constexpr u32 kOffFacing                      = 0x00A3u; // authoritative Capcom facing (1=right, 0=left)
constexpr u32 kOffPosture                     = 0x00A4u;
constexpr u32 kOffSuperJumpFlag               = 0x00AAu; // Verified L_012BE6/L_00D1D8: 1 = Super Jump (enables L/R air steering + Action 0x1C)
constexpr u32 kOffHitstun                     = 0x00D5u;
constexpr u32 kOffSpecialId                   = 0x00D6u; // special move ID within Action 0x2A
constexpr u32 kOffInvulnFlag                  = 0x00F6u;
constexpr u32 kOffAirComboLock                = 0x0100u; // Verified L_012EB0: cleared on air recovery / jump
constexpr u32 kOffAirControlState             = 0x0102u; // Verified L_00E676 vs L_012EC0: 0xFF during juggle/hit, 0x11 when controllable!
constexpr u32 kOffAirMiscFlag                 = 0x010Bu; // Verified L_012BF0: cleared on Super Jump
constexpr u32 kOffAirSpecialUsed0             = 0x0130u; // Verified L_012EB8: cleared on air recovery
constexpr u32 kOffAirSpecialUsed1             = 0x0131u; // Verified L_01375A: must be 0 so air actions/specials work!
constexpr u32 kOffAirChainMask                = 0x0142u; // Verified L_012EC6: Word bitmask of used air buttons (must be 0 for all 6 buttons!)
constexpr u32 kOffAirLandFlag                 = 0x0145u; // Verified L_01257A: cleared on air recovery
constexpr u32 kOffFighterHp                   = 0x0210u;
constexpr u32 kOffSuperLevel                  = 0x0214u;
constexpr u32 kOffGroundY                     = 0x0254u;
constexpr u32 kOffSuperFlashFlag              = 0x0257u; // != 0 during Hyper Combo flash
constexpr u32 kOffSpecialFlag                 = 0x0259u; // 0x08 = Hyper Combo, 0x0C = Team Hyper
constexpr u32 kOffAirState2E2                 = 0x02E2u; // Verified L_012ECA: cleared on air recovery

constexpr u32 kFallbackGravity                = 0x0000C000u;
constexpr i32 kLaunchSpeedX                   = 12;   // px/frame flying backward to opposite wall
constexpr i32 kMaxPlayerSepX                  = 305;  // Wall boundary relative to defender / camera

struct AnimSeqInfo {
    u32 seq_addr = 0u;
    u16 kf_count = 0u;
};

[[nodiscard]] AnimSeqInfo resolve_rom_anim(
    const MemoryBus& bus, u16 char_id2, u32 bank_d0, u32 anim_d1) noexcept {
    AnimSeqInfo info{};
    const u32 root = bus.read32(kRomAnimTable + static_cast<u32>(char_id2) * 2u);
    if (root < 0x00010000u || root >= kRomLimit) return info;

    const i16 bank_off = static_cast<i16>(bus.read16(root + bank_d0));
    const i32 bank_signed = static_cast<i32>(root) + static_cast<i32>(bank_off);
    if (bank_signed < 0x00010000 || bank_signed >= static_cast<i32>(kRomLimit)) return info;
    const u32 bank = static_cast<u32>(bank_signed);

    const u16 seq_off = bus.read16(bank + anim_d1);
    const u32 seq = bank + static_cast<u32>(seq_off);
    if (seq < 0x00010000u || seq + 16u >= kRomLimit) return info;

    u16 count = 0u;
    u32 p = seq;
    while (count < 20u && p + 16u < kRomLimit) {
        const u16 dur = bus.read16(p + 2u);
        ++count;
        p += 16u;
        if ((dur & 0x8000u) != 0u || (dur & 0x7FFFu) == 0u) break;
    }

    info.seq_addr = seq;
    info.kf_count = count;
    return info;
}

void stamp_sprite_only(MemoryBus& bus, u32 slot_base, u32 seq_addr, u16 kf_idx) noexcept {
    if (seq_addr < 0x00010000u || seq_addr + static_cast<u32>(kf_idx) * 16u + 16u >= kRomLimit) {
        return;
    }
    const u32 frame_addr = seq_addr + static_cast<u32>(kf_idx) * 16u;
    const u32 spr_ptr    = bus.read32(frame_addr + 4u);
    if (spr_ptr < 0x00010000u || spr_ptr >= kRomLimit) return;

    bus.write16(slot_base + kOffAnimTimer, 0x0010u);
    bus.write32(slot_base + kOffSpritePtr, spr_ptr);
    bus.write16(slot_base + kOffAnimMeta1, 0x0000u); // Keeps Storm/Magneto detached cape hidden cleanly
}

/// Select the authentic keyframe inside a ROM animation sequence using its native keyframe durations,
/// scaled smoothly across `total_frames` so every fighter's Bank 0x0E 3P Advancing Guard plays faithfully.
[[nodiscard]] u16 select_rom_keyframe_by_duration(
    const MemoryBus& bus, u32 seq_addr, u16 kf_count, u32 frame_1based, u32 total_frames) noexcept {
    if (seq_addr < 0x00010000u || kf_count <= 1u) return 0u;
    u32 total_rom_ticks = 0u;
    for (u16 i = 0u; i < kf_count; ++i) {
        const u32 addr = seq_addr + static_cast<u32>(i) * 16u;
        if (addr + 16u >= kRomLimit) break;
        const u32 dur = static_cast<u32>(bus.read16(addr + 2u) & 0x7FFFu);
        total_rom_ticks += (dur > 0u) ? dur : 1u;
    }
    if (total_rom_ticks == 0u) return 0u;

    const u32 target_tick = ((frame_1based > 0u ? (frame_1based - 1u) : 0u) * total_rom_ticks) /
                            std::max<u32>(1u, total_frames);
    u32 accum = 0u;
    for (u16 i = 0u; i < kf_count; ++i) {
        const u32 addr = seq_addr + static_cast<u32>(i) * 16u;
        if (addr + 16u >= kRomLimit) break;
        const u32 dur = static_cast<u32>(bus.read16(addr + 2u) & 0x7FFFu);
        accum += (dur > 0u) ? dur : 1u;
        if (target_tick < accum) return i;
    }
    return static_cast<u16>(kf_count - 1u);
}

void restore_standing_idle(MemoryBus& bus, u32 slot_base) noexcept {
    bus.write16(slot_base + kOffControl, 0u);
    bus.write16(slot_base + kOffSubState, 0u);
    bus.write16(slot_base + kOffSubSubState, 0u);
    bus.write32(slot_base + kOffVelX, 0u);
    bus.write32(slot_base + kOffAccX, 0u);
    bus.write32(slot_base + kOffVelY, 0u);
    bus.write32(slot_base + kOffAccY, 0u);
    bus.write8(slot_base + kOffPosture, 0u);
    bus.write8(slot_base + kOffActionState, 0x00u);
    bus.write8(slot_base + kOffActionSubFlag, 0xFFu);
    bus.write8(slot_base + kOffAnimBank, 0x00u);
    bus.write8(slot_base + kOffAnimIdx, 0x00u);
    bus.write8(slot_base + kOffSuperJumpFlag, 0u);
    bus.write8(slot_base + kOffAirComboLock, 0u);
    bus.write8(slot_base + kOffAirControlState, 0x11u);
    bus.write8(slot_base + kOffAirMiscFlag, 0u);
    bus.write8(slot_base + kOffAirSpecialUsed0, 0u);
    bus.write8(slot_base + kOffAirSpecialUsed1, 0u);
    bus.write16(slot_base + kOffAirChainMask, 0u);
    bus.write8(slot_base + kOffAirLandFlag, 0u);
    bus.write8(slot_base + kOffAirState2E2, 0u);
    bus.write8(slot_base + kOffHitstun, 0u);
    bus.write8(slot_base + kOffHitstop, 0u);
    bus.write8(slot_base + kOffCanBeHit, 0x80u);
    bus.write16(slot_base + kOffInvulnFlag, 0u);

    const u16 cid2 = bus.read16(slot_base + kOffCharId2);
    const auto idle_info = resolve_rom_anim(bus, cid2, kBankIdle, kAnimIdle);
    if (idle_info.seq_addr >= 0x00010000u && idle_info.kf_count >= 2u) {
        const u16 flg = bus.read16(idle_info.seq_addr + 0u);
        const u16 dur = static_cast<u16>(bus.read16(idle_info.seq_addr + 2u) & 0x7FFFu);
        const u32 spr = bus.read32(idle_info.seq_addr + 4u);
        const u16 m1  = bus.read16(idle_info.seq_addr + 12u);
        bus.write32(slot_base + kOffAnimCur, idle_info.seq_addr);
        bus.write32(slot_base + kOffAnimNext, idle_info.seq_addr + 16u);
        bus.write16(slot_base + kOffAnimFlags, flg);
        bus.write16(slot_base + kOffAnimTimer, dur > 0u ? dur : 4u);
        bus.write32(slot_base + kOffSpritePtr, spr);
        bus.write16(slot_base + kOffAnimMeta1, m1);
    } else {
        bus.write16(slot_base + kOffAnimTimer, 1u);
    }
}

void restore_air_fall(MemoryBus& bus, u32 slot_base, u32 saved_acc_y) noexcept {
    // Verified L_012BE0..L_012C04 + L_012EAA..L_012ECA + L_00D1D8..L_00D208:
    // Full Capcom Super Jump air-recovery state:
    // - $AA = 1, ActionState = 0x1C, SubState = 2 -> enables Left/Right mid-air steering!
    // - $102 = 0x11 (clears juggle's 0xFF lock!), $142 = 0 (all 6 buttons free!),
    //   $100/$10B/$130/$131/$145/$2E2 = 0 -> enables all 6 normals, air specials (Tornado Claw), air dash & air block!
    bus.write16(slot_base + kOffControl, 0u);
    bus.write16(slot_base + kOffSubState, 2u);
    bus.write16(slot_base + kOffSubSubState, 0u);
    bus.write32(slot_base + kOffVelX, 0u);
    bus.write32(slot_base + kOffAccX, 0u);
    bus.write32(slot_base + kOffVelY, 0u);
    bus.write32(slot_base + kOffAccY, saved_acc_y != 0u ? saved_acc_y : 0x00006000u);
    bus.write8(slot_base + kOffPosture, 4u);
    bus.write8(slot_base + kOffActionState, 0x1Cu);
    bus.write8(slot_base + kOffActionSubFlag, 0xFFu);
    bus.write8(slot_base + kOffSuperJumpFlag, 1u);
    bus.write8(slot_base + kOffAirComboLock, 0u);
    bus.write8(slot_base + kOffAirControlState, 0x11u);
    bus.write8(slot_base + kOffAirMiscFlag, 0u);
    bus.write8(slot_base + kOffAirSpecialUsed0, 0u);
    bus.write8(slot_base + kOffAirSpecialUsed1, 0u);
    bus.write16(slot_base + kOffAirChainMask, 0u);
    bus.write8(slot_base + kOffAirLandFlag, 0u);
    bus.write8(slot_base + kOffAirState2E2, 0u);
    bus.write8(slot_base + kOffAnimBank, static_cast<u8>(kBankJumpFall));
    bus.write8(slot_base + kOffAnimIdx, static_cast<u8>(kAnimNeutralFall));
    bus.write8(slot_base + kOffHitstun, 0u);
    bus.write8(slot_base + kOffHitstop, 0u);
    bus.write8(slot_base + kOffCanBeHit, 0x80u);
    bus.write16(slot_base + kOffInvulnFlag, 0u);

    const u16 cid2 = bus.read16(slot_base + kOffCharId2);
    const auto fall_info = resolve_rom_anim(bus, cid2, kBankJumpFall, kAnimNeutralFall);
    if (fall_info.seq_addr >= 0x00010000u && fall_info.kf_count >= 1u) {
        const u16 flg = bus.read16(fall_info.seq_addr + 0u);
        const u16 dur = static_cast<u16>(bus.read16(fall_info.seq_addr + 2u) & 0x7FFFu);
        const u32 spr = bus.read32(fall_info.seq_addr + 4u);
        const u16 m1  = bus.read16(fall_info.seq_addr + 12u);
        bus.write32(slot_base + kOffAnimCur, fall_info.seq_addr);
        bus.write32(slot_base + kOffAnimNext,
                    fall_info.kf_count >= 2u ? (fall_info.seq_addr + 16u) : fall_info.seq_addr);
        bus.write16(slot_base + kOffAnimFlags, flg);
        bus.write16(slot_base + kOffAnimTimer, dur > 0u ? dur : 4u);
        bus.write32(slot_base + kOffSpritePtr, spr);
        bus.write16(slot_base + kOffAnimMeta1, m1);
    } else {
        bus.write16(slot_base + kOffAnimTimer, 1u);
    }
}

[[nodiscard]] bool is_guard_action(u8 action) noexcept {
    return action == 0x24u || action == 0x26u;
}

[[nodiscard]] bool is_opponent_in_super(const MemoryBus& bus, u32 opp_point_base, u32 opp_part_base) noexcept {
    // Only true Hyper Combos ($259 == 0x08 Hyper, 0x0C Team Hyper, or $257 Super Flash != 0)
    // block Combo Breaker. Regular special moves (e.g. Cyclops Gene Splice / Optic Blast,
    // Hadouken) use $259 in 0x02..0x06 and must NOT be misclassified as Hypers!
    if (bus.read8(opp_point_base + kOffActive) != 0u) {
        if (bus.read8(opp_point_base + kOffSpecialFlag) >= 0x08u ||
            bus.read8(opp_point_base + kOffSuperFlashFlag) != 0u) {
            return true;
        }
    }
    if (bus.read8(opp_part_base + kOffActive) != 0u) {
        if (bus.read8(opp_part_base + kOffSpecialFlag) >= 0x08u ||
            bus.read8(opp_part_base + kOffSuperFlashFlag) != 0u) {
            return true;
        }
    }
    return false;
}

[[nodiscard]] bool is_taking_combo(
    const MemoryBus& bus,
    u32 slot_base,
    u32 opp_point_base,
    u32 opp_part_base,
    u8 opp_special_count) noexcept {
    // Never allow Combo Breaker during an opponent's Hyper/Super Combo (e.g. Final Atomic Buster,
    // Shinku Hadouken, Berserker Barrage X, Team Hyper) or while locked in a Throw / Command Grab!
    if (is_opponent_in_super(bus, opp_point_base, opp_part_base)) return false;

    const u8 action = bus.read8(slot_base + kOffActionState);
    if (action == 0x28u) return false; // Throw/Grab state

    const u16 ctrl = bus.read16(slot_base + kOffControl);
    // Verified L_00C4BC..L_00C4CA: $06 == 0x0004 or 0x0008 is Throw / Command Grab victim lock
    // (e.g. Zangief SPD/FAB, Rogue Kiss), while 0x0002 / 0x000C is normal hitstun/juggle.
    if (ctrl == 0x0004u || ctrl == 0x0008u) return false;

    const u8 posture = bus.read8(slot_base + kOffPosture);
    if (posture == 6u) return false; // Already lying flat knocked down

    const bool spam_unlocked = (opp_special_count > ComboBreakerSystem::kProjectileSpamThreshold);
    if (is_guard_action(action)) {
        // Normal blocking preserves Parry & Guard Cancel Roll; only unlock Combo Breaker on guard
        // when the opponent is spamming projectiles/specials (> 3 consecutive times).
        return spam_unlocked;
    }

    const u8 hitstun = bus.read8(slot_base + kOffHitstun);
    const bool in_hitstun = (ctrl != 0u || hitstun != 0u || action == 0x34u || action == 0x36u);
    if (!in_hitstun) return false;

    // Airborne juggle/hitstun (e.g. Cyclops launcher -> Shoryuken/Optic Blast infinite) is ALWAYS
    // breakable — the defender cannot ground-parry while airborne anyway!
    if (posture == 4u) return true;

    // Grounded hitstun: close-range combos (<= kMeleeBreakRangePx) are always breakable;
    // ranged grounded projectiles/specials preserve Parry for the first 3 casts and unlock
    // Combo Breaker starting on the 4th consecutive cast (opp_special_count > 3).
    if (bus.read8(opp_point_base + kOffActive) != 0u) {
        const i32 my_x  = static_cast<i32>(static_cast<i16>(bus.read16(slot_base + kOffPosX)));
        const i32 opp_x = static_cast<i32>(static_cast<i16>(bus.read16(opp_point_base + kOffPosX)));
        const i32 abs_dx = (my_x >= opp_x) ? (my_x - opp_x) : (opp_x - my_x);
        const u8 opp_act = bus.read8(opp_point_base + kOffActionState);
        const u8 opp_sf  = bus.read8(opp_point_base + kOffSpecialFlag);
        const bool ranged_special = (abs_dx > ComboBreakerSystem::kMeleeBreakRangePx) &&
                                    (opp_act == 0x2Au || (opp_sf > 0u && opp_sf < 0x08u) || opp_special_count > 0u);
        if (ranged_special && !spam_unlocked) {
            return false;
        }
    }
    return true;
}

} // namespace

void ComboBreakerSystem::reset() noexcept {
    defenders_ = {};
    launches_ = {};
}

bool ComboBreakerSystem::is_eligible_char(u16 char_id2) noexcept {
    return (char_id2 <= 0x0024u) && ((char_id2 & 1u) == 0u) && (char_id2 != 0x0010u);
}

u8 ComboBreakerSystem::pre_frame(MemoryBus& bus) noexcept {
    if (mode_ == ComboBreakerMode::Off) return 0u;

    const bool battle_live = (bus.read8(kAddrInGame) == 1u) && (bus.read16(kAddrBattleHudOn) != 0u) && (bus.read8(kAddrRoundState) == 0x08u);
    if (!battle_live) {
        reset();
        return 0u;
    }

    const bool super_freeze = (bus.read8(kAddrSuperFreeze) != 0u);
    u8 triggered_mask = 0u;

    // 1. Update active Advancing-Guard horizontal pushback on opponent
    //    (100% authentic 3P Pushblock feel: only pushes PosX away smoothly, stops immediately at wall,
    //     NEVER freezes PosY/gravity/animation or steals opponent's air/ground control!)
    for (int p = 0; p < 2; ++p) {
        auto& ls = launches_[static_cast<std::size_t>(p)];
        if (ls.wall_vfx_timer > 0u && !super_freeze) --ls.wall_vfx_timer;
        if (ls.phase == static_cast<u8>(LaunchPhase::None)) continue;

        const u32 slot_base = kAddrPointBase[static_cast<std::size_t>(p)];
        const u32 def_base  = kAddrPointBase[static_cast<std::size_t>(1 - p)];
        if (bus.read8(slot_base + kOffActive) == 0u) {
            ls = {};
            continue;
        }

        if (super_freeze) continue;

        ++ls.timer;
        const i32 cur_x = static_cast<i32>(static_cast<i16>(bus.read16(slot_base + kOffPosX)));
        const i32 def_x = static_cast<i32>(static_cast<i16>(bus.read16(def_base + kOffPosX)));

        // If Capcom's native stage/camera wall clamp stopped horizontal push last frame, end pushback immediately!
        bool hit_wall = false;
        if (ls.timer > 1u) {
            const i32 progressed = (cur_x - static_cast<i32>(ls.prev_x)) * static_cast<i32>(ls.dir_x);
            if (progressed <= 1) {
                hit_wall = true;
            }
        }

        // Smooth decelerating Advancing Guard push curve (14 -> 3 px/frame over 14 frames)
        const i32 step_x = std::max<i32>(3, 15 - static_cast<i32>(ls.timer));
        i32 next_x = cur_x + static_cast<i32>(ls.dir_x) * step_x;

        i32 min_sep_x = std::max(-0x0400, def_x - kMaxPlayerSepX);
        i32 max_sep_x = std::min( 0x0600, def_x + kMaxPlayerSepX);
        const u8 cam_layer = bus.read8(slot_base + ram::kOffCamLayer);
        const u32 cam_base = ram::camera_base_for_layer(cam_layer);
        const i32 cam_x = static_cast<i32>(static_cast<i16>(bus.read16(cam_base + ram::kOffCamX)));
        // Visible CPS-2 384px viewport maps world_x = cam_x + obj_xoffs + [0..384]
        // (verified parry_system.cpp / ppu_renderer.cpp: obj_xoffs = 64 -> symmetric 24px wall margins!)
        const i32 obj_xoffs = static_cast<i32>(bus.ppu().obj_x_offset() & 0x3FFu);
        const i32 screen_origin_x = (obj_xoffs >= 0 && obj_xoffs <= 128) ? obj_xoffs : 64;
        if (cam_x >= -0x0400 && cam_x <= 0x0600) {
            min_sep_x = std::max(min_sep_x, cam_x + screen_origin_x + 24);
            max_sep_x = std::min(max_sep_x, cam_x + screen_origin_x + 360);
        }
        if (ls.dir_x < 0 && next_x <= min_sep_x) {
            next_x = min_sep_x;
            hit_wall = true;
        } else if (ls.dir_x > 0 && next_x >= max_sep_x) {
            next_x = max_sep_x;
            hit_wall = true;
        }

        ls.prev_x = static_cast<i16>(cur_x);
        bus.write16(slot_base + kOffPosX, static_cast<u16>(static_cast<i16>(next_x)));

        if (hit_wall || ls.timer >= kPushbackFrames) {
            ls.phase = static_cast<u8>(LaunchPhase::None);
            ls.timer = 0u;
        }
    }

    // 2. Update defenders & detect new MP+MK Combo Breaker triggers
    for (int p = 0; p < 2; ++p) {
        auto& ds = defenders_[static_cast<std::size_t>(p)];
        auto& opp_ls = launches_[static_cast<std::size_t>(1 - p)];
        const u32 slot_base = kAddrPointBase[static_cast<std::size_t>(p)];
        const u32 opp_base  = kAddrPointBase[static_cast<std::size_t>(1 - p)];
        const u32 part_base = kAddrPartnerBase[static_cast<std::size_t>(p)];

        if (ds.vfx_timer > 0u && !super_freeze) --ds.vfx_timer;
        if (ds.cooldown > 0u && !super_freeze)  --ds.cooldown;
        if (ds.mp_recent > 0u) --ds.mp_recent;
        if (ds.mk_recent > 0u) --ds.mk_recent;

        // Track consecutive opponent special/projectile casts within a rolling 180f window
        // so > 3 repeated projectiles (e.g. Optic Blast / Hadouken spam) unlock Combo Breaker
        // while keeping Parry primary on the first 3 grounded projectiles.
        if (!super_freeze && bus.read8(opp_base + kOffActive) != 0u) {
            const u16 opp_ctrl = bus.read16(opp_base + kOffControl);
            const u8  opp_act  = bus.read8(opp_base + kOffActionState);
            const u8  opp_sf   = bus.read8(opp_base + kOffSpecialFlag);
            const u8  opp_sid  = bus.read8(opp_base + kOffSpecialId);
            const bool opp_is_special = (opp_act == 0x2Au) && (opp_sf < 0x08u) &&
                                        (bus.read8(opp_base + kOffSuperFlashFlag) == 0u);
            if (opp_ctrl != 0u) {
                // Opponent was hit/interrupted -> reset spam counter cleanly
                ds.opp_special_count = 0u;
                ds.opp_special_window = 0u;
                ds.opp_prev_special = 0u;
            } else {
                if (opp_is_special && (ds.opp_prev_special == 0u || opp_sid != ds.opp_last_special_id)) {
                    if (ds.opp_special_count < 255u) ++ds.opp_special_count;
                    ds.opp_special_window = kSpecialRepeatWindow;
                    ds.opp_last_special_id = opp_sid;
                } else if (ds.opp_special_window > 0u) {
                    --ds.opp_special_window;
                    if (ds.opp_special_window == 0u) {
                        ds.opp_special_count = 0u;
                    }
                }
                ds.opp_prev_special = opp_is_special ? 1u : 0u;
            }
        }

        PlayerInput& inp = (p == 0) ? bus.input().p1 : bus.input().p2;
        const bool mp_now = inp.mp;
        const bool mk_now = inp.mk;
        const bool mp_rising = mp_now && (ds.prev_mp == 0u);
        const bool mk_rising = mk_now && (ds.prev_mk == 0u);
        ds.prev_mp = mp_now ? 1u : 0u;
        ds.prev_mk = mk_now ? 1u : 0u;

        if (ds.swallow_mp_mk != 0u && !mp_now && !mk_now) {
            ds.swallow_mp_mk = 0u;
        }

        if (bus.read8(slot_base + kOffActive) == 0u) {
            ds.active = 0u;
            ds.frame = 0u;
            continue;
        }

        // Active defender animation (Frames 1..8 Guard+Shield -> Frames 9..22 Advancing Guard Push)
        if (ds.active != 0u) {
            inp.lp = inp.mp = inp.hp = inp.lk = inp.mk = inp.hk = false;
            inp.up = inp.down = inp.left = inp.right = false;

            if (!super_freeze) {
                ++ds.frame;

                if (ds.frame > kTotalDefenderFrames) {
                    ds.active = 0u;
                    ds.frame = 0u;
                    ds.cooldown = kCooldownFrames;
                    ds.swallow_mp_mk = 0u; // Never block MP or MK once Combo Breaker finishes!
                    if (ds.in_air != 0u) {
                        restore_air_fall(bus, slot_base, ds.saved_acc_y);
                    } else {
                        restore_standing_idle(bus, slot_base);
                    }
                    continue;
                }

                // Hold Hitstop=2 so M68k freezes the fighter's Idle/Fall animation state machine
                // (never overwriting $40 SpritePtr during step_frame!) while sub_01E800 still renders
                // our stamped Guard (1..4) -> Extended-Arm Push (5..18) sprite to CPS-2 OBJ RAM!
                bus.write16(slot_base + kOffControl, 0u);
                bus.write16(slot_base + kOffSubState, 0u);
                bus.write16(slot_base + kOffSubSubState, 0u);
                bus.write8(slot_base + kOffActionState, 0x00u);
                bus.write8(slot_base + kOffActionSubFlag, 0xFFu);
                bus.write8(slot_base + kOffPosture, ds.in_air != 0u ? 4u : 0u);
                bus.write8(slot_base + kOffHitstun, 0u);
                bus.write8(slot_base + kOffHitstop, 2u);
                bus.write32(slot_base + kOffVelX, 0u);
                bus.write32(slot_base + kOffAccX, 0u);
                bus.write32(slot_base + kOffVelY, 0u);
                bus.write32(slot_base + kOffAccY, 0u);
                bus.write16(slot_base + kOffAttackBox0, 0u);
                bus.write16(slot_base + kOffAttackBox1, 0u);
                bus.write8(slot_base + kOffCanBeHit, 0x00u);
                bus.write16(slot_base + kOffInvulnFlag, 1u);

                // Play 100% native ROM Bank 0x0E (3P Advancing Guard) using its authentic keyframe timings
                if (ds.push_seq_addr != 0u && ds.push_kf_count > 0u) {
                    const u16 kf = select_rom_keyframe_by_duration(
                        bus, ds.push_seq_addr, ds.push_kf_count, ds.frame, kTotalDefenderFrames);
                    stamp_sprite_only(bus, slot_base, ds.push_seq_addr, kf);
                }
            }
            continue;
        }

        if (ds.swallow_mp_mk != 0u) {
            inp.mp = false;
            inp.mk = false;
        }

        if (super_freeze || ds.cooldown > 0u) continue;

        const u16 char_id2 = bus.read16(slot_base + kOffCharId2);
        if (!is_eligible_char(char_id2)) continue;

        // Track 3-frame simultaneous MP+MK window
        if (mp_rising) ds.mp_recent = kSimultaneousWindow;
        if (mk_rising) ds.mk_recent = kSimultaneousWindow;

        const bool chord_triggered =
            (mp_now && mk_now && (mp_rising || mk_rising)) ||
            (mp_rising && ds.mk_recent > 0u) ||
            (mk_rising && ds.mp_recent > 0u);

        if (!chord_triggered) continue;

        // Must be taking a normal/special combo (NOT a Super/Hyper Combo or Throw/Command Grab)
        // and have >= 1 Super stock.
        const u32 opp_part_base = kAddrPartnerBase[static_cast<std::size_t>(1 - p)];
        if (!is_taking_combo(bus, slot_base, opp_base, opp_part_base, ds.opp_special_count)) continue;
        const u8 stocks = bus.read8(slot_base + kOffSuperLevel);
        if (stocks < 1u) continue;

        // Spend 1 Super stock (synced between Point & Partner)
        const u8 next_stocks = static_cast<u8>(stocks - 1u);
        bus.write8(slot_base + kOffSuperLevel, next_stocks);
        bus.write8(part_base + kOffSuperLevel, next_stocks);

        // Swallow MP+MK completely
        inp.mp = false;
        inp.mk = false;
        ds.swallow_mp_mk = 1u;
        ds.mp_recent = 0u;
        ds.mk_recent = 0u;

        const u8 posture = bus.read8(slot_base + kOffPosture);
        const bool airborne = (posture == 4u);
        const i16 my_x  = static_cast<i16>(bus.read16(slot_base + kOffPosX));
        const i16 opp_x = static_cast<i16>(bus.read16(opp_base + kOffPosX));
        const bool face_right = (my_x <= opp_x);

        const u8 face_bit = face_right ? 1u : 0u;
        bus.write8(slot_base + kOffFacing, face_bit);
        const u8 flip = static_cast<u8>((bus.read8(slot_base + kOffSpriteFlip) & 0xFEu) | face_bit);
        bus.write8(slot_base + kOffSpriteFlip, flip);

        ds.active      = 1u;
        ds.frame       = 1u;
        ds.in_air      = airborne ? 1u : 0u;
        ds.facing_dir  = face_right ? 1 : -1;
        ds.saved_acc_y = bus.read32(slot_base + kOffAccY);
        if (ds.saved_acc_y == 0u) ds.saved_acc_y = kFallbackGravity;
        ds.vfx_timer   = kCalloutFrames;
        ds.opp_special_count  = 0u;
        ds.opp_special_window = 0u;

        const u32 guard_bank = airborne ? kBankAirGuard : kBankGroundGuard;
        const auto g_info = resolve_rom_anim(bus, char_id2, guard_bank, airborne ? kAnimAirGuard : kAnimStandGuard);
        const auto p_info = resolve_rom_anim(bus, char_id2, kBankAdvGuard, airborne ? kAnimAirPush : kAnimStandPush);
        ds.guard_seq_addr = g_info.seq_addr;
        ds.guard_kf_count = g_info.kf_count;
        ds.push_seq_addr  = p_info.seq_addr;
        ds.push_kf_count  = p_info.kf_count;

        // Clear hitstun immediately and apply Frame 1 native 3P Advancing Guard (Bank 0x0E) + Hitstop freeze
        bus.write16(slot_base + kOffControl, 0u);
        bus.write16(slot_base + kOffSubState, 0u);
        bus.write16(slot_base + kOffSubSubState, 0u);
        bus.write8(slot_base + kOffActionState, 0x00u);
        bus.write8(slot_base + kOffActionSubFlag, 0xFFu);
        bus.write8(slot_base + kOffHitstun, 0u);
        bus.write8(slot_base + kOffHitstop, 2u);
        bus.write32(slot_base + kOffVelX, 0u);
        bus.write32(slot_base + kOffVelY, 0u);
        bus.write32(slot_base + kOffAccY, 0u);
        bus.write8(slot_base + kOffCanBeHit, 0x00u);
        bus.write16(slot_base + kOffInvulnFlag, 1u);
        if (ds.push_seq_addr != 0u) {
            stamp_sprite_only(bus, slot_base, ds.push_seq_addr, 0u);
        }

        // Immediate Advancing-Guard style pushback & Heavy Punch damage (within <= 160 px)
        // Opponent keeps 100% native control & gravity — zero artificial air/wall freeze!
        if (bus.read8(opp_base + kOffActive) != 0u && std::abs(static_cast<int>(opp_x) - static_cast<int>(my_x)) <= 160) {
            const u16 opp_cid2 = bus.read16(opp_base + kOffCharId2);
            if (is_eligible_char(opp_cid2)) {
                const u8 opp_action = bus.read8(opp_base + kOffActionState);
                if (!is_guard_action(opp_action)) {
                    const u16 cur_hp = bus.read16(opp_base + kOffFighterHp);
                    const u16 new_hp = (cur_hp > kBreakerDamageHp)
                        ? static_cast<u16>(cur_hp - kBreakerDamageHp)
                        : 1u;
                    bus.write16(opp_base + kOffFighterHp, new_hp);
                    bus.write16(kAddrHudHp[static_cast<std::size_t>(1 - p)], new_hp);
                }

                opp_ls.phase         = static_cast<u8>(LaunchPhase::Flying);
                opp_ls.timer         = 0u;
                opp_ls.dir_x         = face_right ? 1 : -1;
                opp_ls.vel_y_fp8     = 0;
                opp_ls.prev_x        = opp_x;

                // Cancel active attack hitbox & inward momentum on impact frame only;
                // keep opponent's air/ground control & gravity 100% native!
                bus.write32(opp_base + kOffVelX, 0u);
                bus.write16(opp_base + kOffAttackBox0, 0u);
                bus.write16(opp_base + kOffAttackBox1, 0u);
                bus.write8(opp_base + kOffHitstop, 0u);
            }
        }

        triggered_mask = static_cast<u8>(triggered_mask | (1u << p));
    }

    return triggered_mask;
}

void ComboBreakerSystem::post_frame(MemoryBus& bus) noexcept {
    if (mode_ == ComboBreakerMode::Off) return;
    if (bus.read8(kAddrInGame) != 1u || bus.read16(kAddrBattleHudOn) == 0u || bus.read8(kAddrRoundState) != 0x08u) return;

    for (int p = 0; p < 2; ++p) {
        const u32 slot_base = kAddrPointBase[static_cast<std::size_t>(p)];
        if (bus.read8(slot_base + kOffActive) == 0u) continue;

        if (defenders_[static_cast<std::size_t>(p)].active != 0u) {
            bus.write8(slot_base + kOffHitstop, 2u);
            bus.write8(slot_base + kOffCanBeHit, 0x00u);
            bus.write16(slot_base + kOffInvulnFlag, 1u);
            bus.write16(slot_base + kOffAttackBox0, 0u);
            bus.write16(slot_base + kOffAttackBox1, 0u);
        }
    }
}

bool ComboBreakerSystem::needs_overlay() const noexcept {
    if (mode_ == ComboBreakerMode::Off) return false;
    return defenders_[0].vfx_timer > 0u || defenders_[1].vfx_timer > 0u;
}

void ComboBreakerSystem::render_overlay_rgba(
    const MemoryBus& /*bus*/,
    int canvas_w,
    int canvas_h,
    std::vector<u8>& out_rgba,
    bool clear_canvas) const {
    if (canvas_w <= 0 || canvas_h <= 0) return;
    const std::size_t needed = static_cast<std::size_t>(canvas_w) * static_cast<std::size_t>(canvas_h) * 4u;
    if (clear_canvas || out_rgba.size() != needed) {
        out_rgba.assign(needed, 0u);
    }
    if (!needs_overlay()) return;

    const int ox = (canvas_w - kCps2NativeWidth) / 2;

    for (int p = 0; p < 2; ++p) {
        const auto& ds = defenders_[static_cast<std::size_t>(p)];
        if (ds.vfx_timer == 0u) continue;

        const int age = static_cast<int>(kCalloutFrames) - static_cast<int>(ds.vfx_timer);
        const u8 alpha = (ds.vfx_timer < 12u)
            ? static_cast<u8>((static_cast<u32>(ds.vfx_timer) * 255u) / 12u)
            : 255u;

        // Snappy 6-frame arcade slide-in from the player's side edge (where hit counter sits)
        const int slide = (age < 6) ? ((6 - age) * (6 - age) * 2) : 0;
        const int word2_w = 6 * 16 + 4; // "BREAK!" = 6 glyphs * 16px + italic slant
        const int base_y = 66;          // Right in XMVSF's side hit-counter zone (below 3v3 life bars)

        int base_x = 0;
        if (p == 0) {
            base_x = ox + 12 - slide;
        } else {
            base_x = ox + kCps2NativeWidth - 12 - word2_w + slide;
        }

        // Accent speed-streaks framing the callout
        draw_xmvsf_speed_bars(out_rgba, canvas_w, canvas_h, base_x - 2, base_y + 17, word2_w + 8, p == 0, alpha);
        draw_xmvsf_speed_bars(out_rgba, canvas_w, canvas_h, base_x - 4, base_y + 39, word2_w + 4, p == 0, alpha);

        // Two-line staggered XMVSF arcade logo (Spec 022):
        //   COMBO   (gold -> orange -> ruby metallic gradient)
        //   BREAK!  (white -> electric cyan -> sapphire gradient)
        draw_xmvsf_arcade_text(out_rgba, canvas_w, canvas_h, base_x + 8, base_y,      "COMBO",  ArcadeTextPalette::GoldFire,     2, age, alpha);
        draw_xmvsf_arcade_text(out_rgba, canvas_w, canvas_h, base_x,     base_y + 20, "BREAK!", ArcadeTextPalette::ElectricCyan, 2, age, alpha);
    }
}

ComboBreakerSystem::Snapshot ComboBreakerSystem::capture() const noexcept {
    Snapshot s{};
    s.mode = static_cast<u8>(mode_);
    s.defenders = defenders_;
    s.launches = launches_;
    return s;
}

void ComboBreakerSystem::restore(const Snapshot& snap) noexcept {
    mode_ = static_cast<ComboBreakerMode>(snap.mode <= 1u ? snap.mode : 0u);
    defenders_ = snap.defenders;
    launches_ = snap.launches;
}

} // namespace xmvsf::hal
