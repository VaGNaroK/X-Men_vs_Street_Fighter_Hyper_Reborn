#include "xmvsf/hal/combo_breaker.hpp"

#include <algorithm>
#include <array>
#include <cmath>

#include "xmvsf/hal/memory_bus.hpp"
#include "xmvsf/hal/xmvsf_ram_map.hpp"

namespace xmvsf::hal {

namespace {

// Verified CPS-2 Euro 961004 RAM & ROM addresses (docs/DESCOBERTAS_RUNTIME_961004.md)
constexpr std::array<u32, 2> kAddrPointBase   = {0x00FF4000u, 0x00FF4400u};
constexpr std::array<u32, 2> kAddrPartnerBase = {0x00FF4800u, 0x00FF4C00u};
constexpr std::array<u32, 2> kAddrHudHp       = {0x00FF5040u, 0x00FF5044u};
constexpr u32 kAddrSuperFreeze                = 0x00FF500Au;
constexpr u32 kAddrBattleHudOn                = 0x00FFFA9Cu;

constexpr u32 kRomAnimTable                   = 0x0008A918u;
constexpr u32 kRomLimit                       = 0x00380000u;

// Verified animation banks/indices (Spec 021, docs/DESCOBERTAS_RUNTIME_961004.md §13)
constexpr u32 kBankIdle                       = 0x0000u;
constexpr u32 kAnimIdle                       = 0x0000u;
constexpr u32 kBankGroundGuard                = 0x000Au;
constexpr u32 kAnimStandGuard                 = 0x0000u;
constexpr u32 kBankAirGuard                   = 0x000Cu;
constexpr u32 kAnimAirGuard                   = 0x0000u;
constexpr u32 kBankAdvGuard                   = 0x000Eu; // Verified L_00D060: real Advancing Guard push bank!
constexpr u32 kAnimStandPush                  = 0x0000u; // Standing Advancing Guard push (28f)
constexpr u32 kAnimAirPush                    = 0x0004u; // Air Advancing Guard push (28f)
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
constexpr u32 kOffFacing                      = 0x004Bu;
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
constexpr u32 kOffPosture                     = 0x00A4u;
constexpr u32 kOffHitstun                     = 0x00D5u;
constexpr u32 kOffInvulnFlag                  = 0x00F6u;
constexpr u32 kOffFighterHp                   = 0x0210u;
constexpr u32 kOffSuperLevel                  = 0x0214u;
constexpr u32 kOffGroundY                     = 0x0254u;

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
    bus.write8(slot_base + kOffHitstun, 0u);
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

[[nodiscard]] bool is_guard_action(u8 action) noexcept {
    return action == 0x24u || action == 0x26u;
}

[[nodiscard]] bool is_taking_combo(const MemoryBus& bus, u32 slot_base) noexcept {
    const u8 action = bus.read8(slot_base + kOffActionState);
    if (is_guard_action(action)) return false; // Blocking uses Guard Cancel Roll, not Combo Breaker!
    const u16 ctrl = bus.read16(slot_base + kOffControl);
    const u8 hitstun = bus.read8(slot_base + kOffHitstun);
    const u8 posture = bus.read8(slot_base + kOffPosture);
    if (posture == 6u) return false; // Already lying flat knocked down
    return (ctrl != 0u || hitstun != 0u || action == 0x34u || action == 0x36u);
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

    const bool battle_live = (bus.read16(kAddrBattleHudOn) != 0u);
    if (!battle_live) {
        reset();
        return 0u;
    }

    const bool super_freeze = (bus.read8(kAddrSuperFreeze) != 0u);
    u8 triggered_mask = 0u;

    // 1. Update active launched opponents (Wall-fly -> WallSplat -> Falling -> Knockdown -> Stand)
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

        // Swallow opponent inputs while being blown back by Combo Breaker
        PlayerInput& oinp = (p == 0) ? bus.input().p1 : bus.input().p2;
        oinp.lp = oinp.mp = oinp.hp = oinp.lk = oinp.mk = oinp.hk = false;
        oinp.up = oinp.down = oinp.left = oinp.right = false;

        if (super_freeze) continue;

        bus.write16(slot_base + kOffAttackBox0, 0u);
        bus.write16(slot_base + kOffAttackBox1, 0u);
        bus.write32(slot_base + kOffVelX, 0u);
        bus.write32(slot_base + kOffAccX, 0u);
        bus.write32(slot_base + kOffVelY, 0u);
        bus.write32(slot_base + kOffAccY, 0u);
        bus.write8(slot_base + kOffCanBeHit, 0x00u);
        bus.write16(slot_base + kOffInvulnFlag, 1u);

        const auto phase = static_cast<LaunchPhase>(ls.phase);
        ++ls.timer;

        if (phase == LaunchPhase::Hold) {
            // Held in place while defender shows Guard Shield (frames 1..8); transitions to Flying on frame 9
            bus.write16(slot_base + kOffControl, 0u);
            bus.write8(slot_base + kOffActionState, 0x00u);
            bus.write16(slot_base + kOffAnimTimer, 0x0010u);
            continue;
        }

        if (phase == LaunchPhase::Flying) {
            bus.write16(slot_base + kOffControl, 0u);
            bus.write8(slot_base + kOffActionState, 0x00u);
            bus.write8(slot_base + kOffPosture, 4u);

            const i32 cur_x = static_cast<i32>(static_cast<i16>(bus.read16(slot_base + kOffPosX)));
            const i32 cur_y = static_cast<i32>(static_cast<i16>(bus.read16(slot_base + kOffPosY)));
            const i32 def_x = static_cast<i32>(static_cast<i16>(bus.read16(def_base + kOffPosX)));

            // Detect if Capcom's native M68k stage/camera wall clamp stopped horizontal movement last frame
            bool hit_wall = false;
            if (ls.timer > 1u) {
                const i32 progressed = (cur_x - static_cast<i32>(ls.prev_x)) * static_cast<i32>(ls.dir_x);
                if (progressed <= 2) {
                    hit_wall = true;
                }
            }

            i32 next_x = cur_x + static_cast<i32>(ls.dir_x) * kLaunchSpeedX;
            ls.vel_y_fp8 = static_cast<i16>(ls.vel_y_fp8 + 96); // gentle gravity (+0.375 px/f^2)
            i32 next_y = cur_y + (static_cast<i32>(ls.vel_y_fp8) >> 8);
            if (next_y > static_cast<i32>(ls.ground_y) - 18) {
                next_y = static_cast<i32>(ls.ground_y) - 18;
            }
            if (next_y < 48) next_y = 48;

            // Detect opposite wall / live stage camera edge impact
            i32 min_sep_x = std::max(0x0038, def_x - kMaxPlayerSepX);
            i32 max_sep_x = std::min(0x05C8, def_x + kMaxPlayerSepX);
            const u8 cam_layer = bus.read8(slot_base + ram::kOffCamLayer);
            const u32 cam_base = ram::camera_base_for_layer(cam_layer);
            const i32 cam_x = static_cast<i32>(static_cast<i16>(bus.read16(cam_base + ram::kOffCamX)));
            if (cam_x >= 0 && cam_x <= 0x0500) {
                min_sep_x = std::max(min_sep_x, cam_x + 28);
                max_sep_x = std::min(max_sep_x, cam_x + 356);
            }
            if (ls.dir_x < 0 && next_x <= min_sep_x) {
                next_x = min_sep_x;
                hit_wall = true;
            } else if (ls.dir_x > 0 && next_x >= max_sep_x) {
                next_x = max_sep_x;
                hit_wall = true;
            }
            if (ls.timer >= kMaxLaunchFrames) hit_wall = true;

            if (hit_wall) {
                // Bounce immediately off the wall straight into Falling on the SAME frame (zero air stall!)
                const i32 bounce_x = std::clamp(cur_x - static_cast<i32>(ls.dir_x) * 3, 0x0038, 0x05C8);
                ls.phase = static_cast<u8>(LaunchPhase::Falling);
                ls.timer = 0u;
                ls.vel_y_fp8 = 1024; // +4.0 px/f immediate downward drop off the wall
                ls.wall_vfx_timer = 0u;
                const i32 drop_y = std::min<i32>(cur_y + 4, static_cast<i32>(ls.ground_y));
                bus.write16(slot_base + kOffPosX, static_cast<u16>(static_cast<i16>(bounce_x)));
                bus.write16(slot_base + kOffPosY, static_cast<u16>(static_cast<i16>(drop_y)));
                if (ls.fall_seq_addr != 0u && ls.fall_kf_count > 0u) {
                    stamp_sprite_only(bus, slot_base, ls.fall_seq_addr, 0u);
                }
            } else {
                ls.prev_x = static_cast<i16>(cur_x);
                bus.write16(slot_base + kOffPosX, static_cast<u16>(static_cast<i16>(next_x)));
                bus.write16(slot_base + kOffPosY, static_cast<u16>(static_cast<i16>(next_y)));
                if (ls.fly_seq_addr != 0u && ls.fly_kf_count > 0u) {
                    const u16 kf = static_cast<u16>((ls.timer / 3u) % ls.fly_kf_count);
                    stamp_sprite_only(bus, slot_base, ls.fly_seq_addr, kf);
                }
            }
            continue;
        }

        if (phase == LaunchPhase::WallSplat) {
            ls.phase = static_cast<u8>(LaunchPhase::Falling);
            ls.timer = 0u;
            ls.vel_y_fp8 = 1024;
            continue;
        }

        if (phase == LaunchPhase::Falling) {
            bus.write16(slot_base + kOffControl, 0u);
            bus.write8(slot_base + kOffActionState, 0x00u);
            bus.write8(slot_base + kOffPosture, 4u);

            const i32 cur_x = static_cast<i32>(static_cast<i16>(bus.read16(slot_base + kOffPosX)));
            const i32 cur_y = static_cast<i32>(static_cast<i16>(bus.read16(slot_base + kOffPosY)));
            const i32 next_x = std::clamp(cur_x - static_cast<i32>(ls.dir_x) * 2, 0x0038, 0x05C8);
            ls.vel_y_fp8 = static_cast<i16>(std::min<int>(ls.vel_y_fp8 + 256, 2816));
            const i32 next_y = cur_y + (static_cast<i32>(ls.vel_y_fp8) >> 8);

            bus.write16(slot_base + kOffPosX, static_cast<u16>(static_cast<i16>(next_x)));
            if (next_y >= static_cast<i32>(ls.ground_y) || ls.timer >= 45u) {
                bus.write16(slot_base + kOffPosY, ls.ground_y);
                ls.phase = static_cast<u8>(LaunchPhase::Knockdown);
                ls.timer = 0u;
            } else {
                bus.write16(slot_base + kOffPosY, static_cast<u16>(static_cast<i16>(next_y)));
                if (ls.fall_seq_addr != 0u && ls.fall_kf_count > 0u) {
                    const u16 kf = static_cast<u16>(std::min<u32>(ls.timer / 4u, ls.fall_kf_count - 1u));
                    stamp_sprite_only(bus, slot_base, ls.fall_seq_addr, kf);
                }
            }
            continue;
        }

        if (phase == LaunchPhase::Knockdown) {
            bus.write16(slot_base + kOffControl, 0u);
            bus.write8(slot_base + kOffActionState, 0x00u);
            bus.write8(slot_base + kOffPosture, 6u);
            bus.write16(slot_base + kOffPosY, ls.ground_y);
            if (ls.down_seq_addr != 0u && ls.down_kf_count > 0u) {
                const u16 kf = static_cast<u16>(
                    std::min<u32>((static_cast<u32>(ls.timer) * ls.down_kf_count) / kKnockdownFrames,
                                  ls.down_kf_count - 1u));
                stamp_sprite_only(bus, slot_base, ls.down_seq_addr, kf);
            }
            if (ls.timer >= kKnockdownFrames) {
                restore_standing_idle(bus, slot_base);
                ls.phase = static_cast<u8>(LaunchPhase::None);
                ls.timer = 0u;
            }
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
                if (ds.frame == kGuardPhaseEnd + 1u &&
                    opp_ls.phase == static_cast<u8>(LaunchPhase::Hold)) {
                    // Transition opponent from Hold -> Flying across screen + apply Heavy Punch damage!
                    const u8 opp_action = bus.read8(opp_base + kOffActionState);
                    if (!is_guard_action(opp_action)) {
                        const u16 cur_hp = bus.read16(opp_base + kOffFighterHp);
                        const u16 new_hp = (cur_hp > kBreakerDamageHp)
                            ? static_cast<u16>(cur_hp - kBreakerDamageHp)
                            : 1u; // Leaves 1 HP if nearly dead (avoid abrupt mid-state KO glitch)
                        bus.write16(opp_base + kOffFighterHp, new_hp);
                        bus.write16(kAddrHudHp[static_cast<std::size_t>(1 - p)], new_hp);
                    }
                    opp_ls.phase = static_cast<u8>(LaunchPhase::Flying);
                    opp_ls.timer = 0u;
                    opp_ls.prev_x = static_cast<i16>(bus.read16(opp_base + kOffPosX));
                    const i32 opp_y = static_cast<i32>(static_cast<i16>(bus.read16(opp_base + kOffPosY)));
                    // If already high in the air, launch on a flatter arc so they reach the wall & drop cleanly
                    opp_ls.vel_y_fp8 = (opp_y < static_cast<i32>(opp_ls.ground_y) - 36) ? -512 : -1152;
                }

                if (ds.frame > kTotalDefenderFrames) {
                    ds.active = 0u;
                    ds.frame = 0u;
                    ds.cooldown = kCooldownFrames;
                    if (ds.in_air != 0u) {
                        bus.write16(slot_base + kOffControl, 0u);
                        bus.write8(slot_base + kOffActionState, 0x06u);
                        bus.write8(slot_base + kOffPosture, 4u);
                        bus.write32(slot_base + kOffAccY, ds.saved_acc_y != 0u ? ds.saved_acc_y : kFallbackGravity);
                        bus.write8(slot_base + kOffCanBeHit, 0x80u);
                        bus.write16(slot_base + kOffInvulnFlag, 0u);
                        bus.write16(slot_base + kOffAnimTimer, 1u);
                    } else {
                        restore_standing_idle(bus, slot_base);
                    }
                    continue;
                }

                // Keep defender invincible and playing Guard (1..8) -> Pushblock (9..22)
                bus.write16(slot_base + kOffControl, 0u);
                bus.write16(slot_base + kOffSubState, 0u);
                bus.write16(slot_base + kOffSubSubState, 0u);
                bus.write8(slot_base + kOffActionState, 0x00u);
                bus.write8(slot_base + kOffActionSubFlag, 0xFFu);
                bus.write8(slot_base + kOffPosture, ds.in_air != 0u ? 4u : 0u);
                bus.write8(slot_base + kOffHitstun, 0u);
                bus.write8(slot_base + kOffHitstop, 0u);
                bus.write32(slot_base + kOffVelX, 0u);
                bus.write32(slot_base + kOffAccX, 0u);
                bus.write32(slot_base + kOffVelY, 0u);
                bus.write32(slot_base + kOffAccY, 0u);
                bus.write16(slot_base + kOffAttackBox0, 0u);
                bus.write16(slot_base + kOffAttackBox1, 0u);
                bus.write8(slot_base + kOffCanBeHit, 0x00u);
                bus.write16(slot_base + kOffInvulnFlag, 1u);

                if (ds.frame <= kGuardPhaseEnd) {
                    if (ds.guard_seq_addr != 0u && ds.guard_kf_count > 0u) {
                        const u16 kf = static_cast<u16>(
                            ((static_cast<u32>(ds.frame - 1u)) * ds.guard_kf_count) / kGuardPhaseEnd);
                        stamp_sprite_only(bus, slot_base, ds.guard_seq_addr,
                                          static_cast<u16>(std::min<u16>(kf, static_cast<u16>(ds.guard_kf_count - 1u))));
                    }
                } else {
                    if (ds.push_seq_addr != 0u && ds.push_kf_count > 0u) {
                        const u32 span = static_cast<u32>(kTotalDefenderFrames - kGuardPhaseEnd);
                        const u32 rel = static_cast<u32>(ds.frame - kGuardPhaseEnd - 1u);
                        const u16 kf = static_cast<u16>((rel * ds.push_kf_count) / span);
                        stamp_sprite_only(bus, slot_base, ds.push_seq_addr,
                                          static_cast<u16>(std::min<u16>(kf, static_cast<u16>(ds.push_kf_count - 1u))));
                    }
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

        // Must be taking a combo (hitstun/juggle, ground or air) and have >= 1 Super stock
        if (!is_taking_combo(bus, slot_base)) continue;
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

        u8 facing = bus.read8(slot_base + kOffFacing);
        facing = face_right ? static_cast<u8>(facing | 0x01u) : static_cast<u8>(facing & static_cast<u8>(~0x01u));
        bus.write8(slot_base + kOffFacing, facing);

        ds.active      = 1u;
        ds.frame       = 1u;
        ds.in_air      = airborne ? 1u : 0u;
        ds.facing_dir  = face_right ? 1 : -1;
        ds.saved_acc_y = bus.read32(slot_base + kOffAccY);
        if (ds.saved_acc_y == 0u) ds.saved_acc_y = kFallbackGravity;
        ds.vfx_timer   = kCalloutFrames;

        const u32 guard_bank = airborne ? kBankAirGuard : kBankGroundGuard;
        const auto g_info = resolve_rom_anim(bus, char_id2, guard_bank, airborne ? kAnimAirGuard : kAnimStandGuard);
        const auto p_info = resolve_rom_anim(bus, char_id2, kBankAdvGuard, airborne ? kAnimAirPush : kAnimStandPush);
        ds.guard_seq_addr = g_info.seq_addr;
        ds.guard_kf_count = g_info.kf_count;
        ds.push_seq_addr  = p_info.seq_addr;
        ds.push_kf_count  = p_info.kf_count;

        // Clear hitstun immediately and apply Frame 1 Guard pose + invulnerability
        bus.write16(slot_base + kOffControl, 0u);
        bus.write16(slot_base + kOffSubState, 0u);
        bus.write16(slot_base + kOffSubSubState, 0u);
        bus.write8(slot_base + kOffActionState, 0x00u);
        bus.write8(slot_base + kOffActionSubFlag, 0xFFu);
        bus.write8(slot_base + kOffHitstun, 0u);
        bus.write8(slot_base + kOffHitstop, 0u);
        bus.write32(slot_base + kOffVelX, 0u);
        bus.write32(slot_base + kOffVelY, 0u);
        bus.write32(slot_base + kOffAccY, 0u);
        bus.write8(slot_base + kOffCanBeHit, 0x00u);
        bus.write16(slot_base + kOffInvulnFlag, 1u);
        if (ds.guard_seq_addr != 0u) {
            stamp_sprite_only(bus, slot_base, ds.guard_seq_addr, 0u);
        }

        // Queue opponent interruption & launch (within close/mid combo shockwave range <= 160 px)
        if (bus.read8(opp_base + kOffActive) != 0u && std::abs(static_cast<int>(opp_x) - static_cast<int>(my_x)) <= 160) {
            const u16 opp_cid2 = bus.read16(opp_base + kOffCharId2);
            if (is_eligible_char(opp_cid2)) {
                const auto fly_info  = resolve_rom_anim(bus, opp_cid2, kBankHitKnock, kAnimFlyBack);
                const auto fall_info = resolve_rom_anim(bus, opp_cid2, kBankHitKnock, kAnimWallFall);
                const auto down_info = resolve_rom_anim(bus, opp_cid2, kBankHitKnock, kAnimKnockdown);

                opp_ls.phase         = static_cast<u8>(LaunchPhase::Hold);
                opp_ls.timer         = 0u;
                opp_ls.dir_x         = face_right ? 1 : -1;
                opp_ls.vel_y_fp8     = 0;
                opp_ls.prev_x        = opp_x;
                const u16 opp_gy     = bus.read16(opp_base + kOffGroundY);
                const u16 def_gy     = bus.read16(slot_base + kOffGroundY);
                opp_ls.ground_y      = (opp_gy > 80u && opp_gy < 400u) ? opp_gy
                                     : (def_gy > 80u && def_gy < 400u) ? def_gy : 200u;
                opp_ls.fly_seq_addr  = fly_info.seq_addr;
                opp_ls.fly_kf_count  = fly_info.kf_count;
                opp_ls.fall_seq_addr = fall_info.seq_addr;
                opp_ls.fall_kf_count = fall_info.kf_count;
                opp_ls.down_seq_addr = down_info.seq_addr;
                opp_ls.down_kf_count = down_info.kf_count;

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
    if (bus.read16(kAddrBattleHudOn) == 0u) return;

    for (int p = 0; p < 2; ++p) {
        const u32 slot_base = kAddrPointBase[static_cast<std::size_t>(p)];
        if (bus.read8(slot_base + kOffActive) == 0u) continue;

        if (defenders_[static_cast<std::size_t>(p)].active != 0u) {
            bus.write8(slot_base + kOffCanBeHit, 0x00u);
            bus.write16(slot_base + kOffInvulnFlag, 1u);
            bus.write16(slot_base + kOffAttackBox0, 0u);
            bus.write16(slot_base + kOffAttackBox1, 0u);
        }
        if (launches_[static_cast<std::size_t>(p)].phase != static_cast<u8>(LaunchPhase::None)) {
            bus.write8(slot_base + kOffCanBeHit, 0x00u);
            bus.write16(slot_base + kOffAttackBox0, 0u);
            bus.write16(slot_base + kOffAttackBox1, 0u);
        }
    }
}

bool ComboBreakerSystem::needs_overlay() const noexcept {
    if (mode_ == ComboBreakerMode::Off) return false;
    return defenders_[0].vfx_timer > 0u || defenders_[1].vfx_timer > 0u;
}

namespace {

// Bold 7x9 arcade block font for XMVSF-style "COMBO BREAK!" side callout
struct Glyph7x9 {
    char ch;
    std::array<u8, 9> rows; // 7-bit wide bitmaps (bit 6 = left, bit 0 = right)
};

constexpr std::array<Glyph7x9, 9> kBreakerFont = {{
    {'C', {0x3E, 0x7F, 0x63, 0x60, 0x60, 0x60, 0x63, 0x7F, 0x3E}},
    {'O', {0x3E, 0x7F, 0x63, 0x63, 0x63, 0x63, 0x63, 0x7F, 0x3E}},
    {'M', {0x63, 0x77, 0x7F, 0x7F, 0x6B, 0x63, 0x63, 0x63, 0x63}},
    {'B', {0x7E, 0x7F, 0x63, 0x7E, 0x7E, 0x63, 0x63, 0x7F, 0x7E}},
    {'R', {0x7E, 0x7F, 0x63, 0x63, 0x7E, 0x7C, 0x66, 0x63, 0x63}},
    {'E', {0x7F, 0x7F, 0x60, 0x7E, 0x7E, 0x60, 0x60, 0x7F, 0x7F}},
    {'A', {0x1C, 0x3E, 0x63, 0x63, 0x7F, 0x7F, 0x63, 0x63, 0x63}},
    {'K', {0x63, 0x66, 0x6C, 0x78, 0x78, 0x6C, 0x66, 0x63, 0x63}},
    {'!', {0x1C, 0x1C, 0x1C, 0x1C, 0x1C, 0x1C, 0x00, 0x1C, 0x1C}},
}};

[[nodiscard]] const Glyph7x9* find_breaker_glyph(char ch) noexcept {
    for (const auto& g : kBreakerFont) {
        if (g.ch == ch) return &g;
    }
    return nullptr;
}

void blend_px(std::vector<u8>& buf, int w, int h, int x, int y, u8 r, u8 g, u8 b, u8 a) noexcept {
    if (x < 0 || y < 0 || x >= w || y >= h || a == 0u) return;
    const std::size_t idx = (static_cast<std::size_t>(y) * static_cast<std::size_t>(w) +
                             static_cast<std::size_t>(x)) * 4u;
    if (a == 255u || buf[idx + 3u] == 0u) {
        buf[idx + 0u] = r;
        buf[idx + 1u] = g;
        buf[idx + 2u] = b;
        buf[idx + 3u] = a;
        return;
    }
    const u32 sa = a;
    const u32 inv = 255u - sa;
    buf[idx + 0u] = static_cast<u8>((static_cast<u32>(r) * sa + static_cast<u32>(buf[idx + 0u]) * inv) / 255u);
    buf[idx + 1u] = static_cast<u8>((static_cast<u32>(g) * sa + static_cast<u32>(buf[idx + 1u]) * inv) / 255u);
    buf[idx + 2u] = static_cast<u8>((static_cast<u32>(b) * sa + static_cast<u32>(buf[idx + 2u]) * inv) / 255u);
    buf[idx + 3u] = static_cast<u8>(std::min<u32>(255u, sa + (static_cast<u32>(buf[idx + 3u]) * inv) / 255u));
}

/// Draw italic 2x-scaled XMVSF arcade word with 3D drop shadow, thick black outline,
/// vertical metallic Capcom gradient, and animated diagonal sheen.
void draw_xmvsf_word(
    std::vector<u8>& buf,
    int w,
    int h,
    int x0,
    int y0,
    const char* text,
    bool gold_fire_palette,
    int age,
    u8 alpha) noexcept {
    constexpr int kScale = 2;
    constexpr int kGlyphW = 7;
    constexpr int kGlyphH = 9;
    constexpr int kAdvance = (kGlyphW + 1) * kScale; // 16 px per char
    const bool impact_flash = (age < 4);
    const int sheen_pos = (age - 4) * 5; // animated diagonal metallic glint

    auto sample_glyph_bit = [&](int ci, int gx, int gy) noexcept -> bool {
        if (gx < 0 || gx >= kGlyphW || gy < 0 || gy >= kGlyphH) return false;
        const Glyph7x9* gl = find_breaker_glyph(text[ci]);
        if (!gl) return false;
        return ((gl->rows[static_cast<std::size_t>(gy)] >> (6 - gx)) & 1u) != 0u;
    };

    // Pass 1: 3D drop shadow (+3, +3) and thick 2px black arcade outline
    for (int ci = 0; text[ci] != '\0'; ++ci) {
        const int cx = x0 + ci * kAdvance;
        for (int gy = 0; gy < kGlyphH; ++gy) {
            const int slant = (kGlyphH - 1 - gy) / 2; // dynamic right-leaning italic
            for (int gx = 0; gx < kGlyphW; ++gx) {
                if (!sample_glyph_bit(ci, gx, gy)) continue;
                const int px0 = cx + gx * kScale + slant;
                const int py0 = y0 + gy * kScale;

                // Deep 3D drop shadow
                const u8 sh_a = static_cast<u8>((static_cast<u32>(alpha) * 200u) / 255u);
                for (int dy = 0; dy < kScale; ++dy) {
                    for (int dx = 0; dx < kScale; ++dx) {
                        blend_px(buf, w, h, px0 + dx + 3, py0 + dy + 3, 6u, 10u, 26u, sh_a);
                    }
                }

                // Thick black outline ring around each scaled texel
                for (int oy = -1; oy <= kScale; ++oy) {
                    for (int ox = -1; ox <= kScale; ++ox) {
                        blend_px(buf, w, h, px0 + ox, py0 + oy, 8u, 8u, 16u, alpha);
                    }
                }
            }
        }
    }

    // Pass 2: Vibrant Capcom vertical metallic gradient + specular sheen
    for (int ci = 0; text[ci] != '\0'; ++ci) {
        const int cx = x0 + ci * kAdvance;
        for (int gy = 0; gy < kGlyphH; ++gy) {
            const int slant = (kGlyphH - 1 - gy) / 2;
            for (int gx = 0; gx < kGlyphW; ++gx) {
                if (!sample_glyph_bit(ci, gx, gy)) continue;
                const int px0 = cx + gx * kScale + slant;
                const int py0 = y0 + gy * kScale;

                for (int dy = 0; dy < kScale; ++dy) {
                    const int row18 = gy * kScale + dy; // 0..17
                    u8 r = 255u, g = 255u, b = 255u;
                    if (impact_flash) {
                        r = 255u; g = 255u; b = 255u;
                    } else if (gold_fire_palette) {
                        // Iconic XMVSF "COMBO" gold -> flame orange -> ruby red gradient
                        if (row18 <= 2) {
                            r = 255u; g = 255u; b = 220u; // top highlight
                        } else if (row18 <= 7) {
                            r = 255u; g = static_cast<u8>(240 - (row18 - 3) * 8); b = 48u;
                        } else if (row18 <= 12) {
                            r = 255u; g = static_cast<u8>(185 - (row18 - 8) * 20); b = 20u;
                        } else {
                            r = static_cast<u8>(235 - (row18 - 13) * 14);
                            g = static_cast<u8>(80 - (row18 - 13) * 12);
                            b = 18u;
                        }
                    } else {
                        // Electric Advancing-Guard white -> cyan -> sapphire gradient for "BREAK!"
                        if (row18 <= 2) {
                            r = 245u; g = 255u; b = 255u;
                        } else if (row18 <= 7) {
                            r = static_cast<u8>(140 - (row18 - 3) * 22);
                            g = 248u;
                            b = 255u;
                        } else if (row18 <= 12) {
                            r = 28u;
                            g = static_cast<u8>(215 - (row18 - 8) * 22);
                            b = 255u;
                        } else {
                            r = 18u;
                            g = static_cast<u8>(115 - (row18 - 13) * 14);
                            b = static_cast<u8>(235 - (row18 - 13) * 12);
                        }
                    }

                    for (int dx = 0; dx < kScale; ++dx) {
                        const int lx = (px0 + dx) - x0;
                        const int diag = lx + row18;
                        u8 fr = r, fg = g, fb = b;
                        if (!impact_flash && std::abs(diag - sheen_pos) <= 5) {
                            fr = static_cast<u8>(std::min(255, static_cast<int>(r) + 110));
                            fg = static_cast<u8>(std::min(255, static_cast<int>(g) + 110));
                            fb = static_cast<u8>(std::min(255, static_cast<int>(b) + 110));
                        }
                        blend_px(buf, w, h, px0 + dx, py0 + dy, fr, fg, fb, alpha);
                    }
                }
            }
        }
    }
}

void draw_speed_accent_bars(
    std::vector<u8>& buf, int w, int h, int x0, int y0, int bar_w, bool from_left, u8 alpha) noexcept {
    // Sleek angled Capcom arcade speed-lines behind the "COMBO BREAK!" text
    const u8 bar_a = static_cast<u8>((static_cast<u32>(alpha) * 175u) / 255u);
    for (int row = 0; row < 3; ++row) {
        const int y = y0 + row;
        for (int i = 0; i < bar_w; ++i) {
            const int x = x0 + i + (2 - row);
            const int dist = from_left ? (bar_w - 1 - i) : i;
            const u8 taper_a = static_cast<u8>((static_cast<u32>(bar_a) * static_cast<u32>(dist)) /
                                               static_cast<u32>(std::max(1, bar_w)));
            const u8 r = (row == 1) ? 255u : 64u;
            const u8 g = (row == 1) ? 235u : 230u;
            const u8 b = (row == 1) ? 96u  : 255u;
            blend_px(buf, w, h, x, y, r, g, b, taper_a);
        }
    }
}

} // namespace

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
        draw_speed_accent_bars(out_rgba, canvas_w, canvas_h, base_x - 2, base_y + 17, word2_w + 8, p == 0, alpha);
        draw_speed_accent_bars(out_rgba, canvas_w, canvas_h, base_x - 4, base_y + 39, word2_w + 4, p == 0, alpha);

        // Two-line staggered XMVSF arcade logo:
        //   COMBO   (gold -> orange -> ruby metallic gradient)
        //   BREAK!  (white -> electric cyan -> sapphire gradient)
        draw_xmvsf_word(out_rgba, canvas_w, canvas_h, base_x + 8, base_y,      "COMBO",  true,  age, alpha);
        draw_xmvsf_word(out_rgba, canvas_w, canvas_h, base_x,     base_y + 20, "BREAK!", false, age, alpha);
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
