#include "xmvsf/hal/air_dash.hpp"

#include <algorithm>
#include <array>
#include <cmath>

#include "xmvsf/hal/memory_bus.hpp"
#include "xmvsf/hal/xmvsf_ram_map.hpp"

namespace xmvsf::hal {

namespace {

// Verified CPS-2 M68k fighter RAM offsets (Spec 014 Section 4 & recomp_part_02.cpp:16780..16815)
constexpr std::array<u32, 2> kAddrPointBase = {0x00FF4000u, 0x00FF4400u};
constexpr u32 kAddrSuperFreeze  = 0x00FF500Au; // byte != 0 during global Super Freeze
constexpr u32 kAddrRoundState   = 0x00FF5000u; // -$3000(A5): 0x08 = active live fight (after READY... FIGHT!)
constexpr u32 kAddrInGame       = 0x00FF5100u; // -$2F00(A5): 0 = Attract/Intro/Title, 1 = active human game
constexpr u32 kAddrBattleHudOn  = 0x00FFFA9Cu; // word != 0 when battle HUD is active


constexpr u32 kOffActive        = 0x0000u; // byte
constexpr u32 kOffPosX          = 0x000Cu; // word
constexpr u32 kOffPosXFrac      = 0x000Eu; // word
constexpr u32 kOffPosY          = 0x0010u; // word (CPS-2 screen-like Y: smaller = higher, larger = ground!)

// Authentic Capcom ground-dash white/ice-blue flash streaks (horizontal F/B air dashes only)
constexpr int kFlashTrailBasePx = 18;
constexpr u32 kOffVelX          = 0x0014u; // long (16.16 fixed-point)
constexpr u32 kOffAccX          = 0x0018u; // long (16.16 fixed-point)
constexpr u32 kOffVelY          = 0x001Cu; // long (16.16 fixed-point: NEGATIVE = UP, POSITIVE = DOWN!)
constexpr u32 kOffAccY          = 0x0020u; // long (16.16 fixed-point: POSITIVE = downward gravity, e.g. +0xC000!)
constexpr u32 kOffCamLayer      = 0x0030u; // byte: camera layer offset into 0x01E7EC table (sub_00EC88)
constexpr u32 kOffAnimCur       = 0x0034u; // long ($34: current anim frame ptr)
constexpr u32 kOffAnimNext      = 0x0038u; // long ($38: next anim frame ptr)
constexpr u32 kOffAnimTimer     = 0x003Eu; // word ($3E: frames remaining on current keyframe)
constexpr u32 kOffSpritePtr     = 0x0040u; // long ($40: sprite pointer)
constexpr u32 kOffSpriteFlip    = 0x004Bu; // byte: bit0 = 1 facing right (mirrors $A3)
constexpr u32 kRomAnimTable     = 0x0008A918u; // Universal animation root table (sub_010380)
constexpr u32 kRomLimit         = 0x00380000u; // 3.5 MB M68k program ROM ceiling
constexpr u32 kOffCharId2       = 0x0052u; // word (0x00..0x24 even)
constexpr u32 kOffActionState   = 0x00A0u; // byte (0x06=jump, 0x1C=super-jump, 0x24/0x26=air normal, 0x2A=special/hyper)
constexpr u32 kOffPrevAction    = 0x00A1u; // byte: previous action state
constexpr u32 kOffFacing        = 0x00A3u; // byte: authoritative Capcom facing (1=right, 0=left)
constexpr u32 kOffAirState      = 0x00A4u; // byte (0=ground, 2=crouch, 4/6=airborne)
constexpr u32 kOffChainLevel    = 0x00A7u; // byte: Magic Series chain level (013058: CMP.B $A7(A6), D0)
constexpr u32 kOffSuperJumpFlag = 0x00AAu; // byte: != 0 during Super Jump (012784)
constexpr u32 kOffSubState      = 0x0008u; // word: action sub-state (0x02 = airborne active/neutral)
constexpr u32 kOffAtkFlags      = 0x0064u; // byte: active attack/hitbox flags (013032: BEQ -> accept any button!)
constexpr u32 kOffHitLatch      = 0x0084u; // byte: attack contact/cancel latch (0139B8)
constexpr u32 kOffHitstop       = 0x0085u; // byte: hitstop freeze timer
constexpr u32 kOffAirChainFlag  = 0x00F1u; // byte: air normal chain counter (012D6C)
constexpr u32 kOffRecoveryFlag  = 0x013Au; // byte: attack recovery flag (012D40)
constexpr u32 kOffAtkLockout    = 0x0147u; // byte: attack lockout flag (012F88: TST.B $147(A6))
constexpr u32 kOffHurtState     = 0x0006u; // word: control (0 = own control, 4=guard, 6=hitstun/knockdown, 8=thrown)
constexpr u32 kOffGroundY       = 0x0254u; // word fighter ground Y (00F08C: MOVE.W $254(A6), D0)

// Spec 014 physics constants (authentic Magneto/Storm air-dash speed & feel).
// Horizontal speed is applied directly to PosX each frame (with VelX zeroed during the burst)
// because Capcom's native jump/super-jump air-control routine clamps/overwrites $14(A6) VelX every frame!
constexpr i32 kFwdStepPx        = 11;         // +11 px/frame true horizontal forward burst (~132 px over 12f)
constexpr i32 kBackStepPx       = 10;         // +10 px/frame true horizontal back burst (~110 px over 11f)
constexpr i32 kDiagStepPx       = 8;          // +8 px/frame horizontal component on diagonals (Storm/Magneto parity)
constexpr i32 kDiagSpeedY       = 0x00070000; // 7.0 px/frame vertical component on diagonals (Storm/Magneto parity)
constexpr i32 kVertUpSpeedY     = 0x00060000; // 6.0 px/frame upward (controlled height, never leaves top of screen)
constexpr i32 kVertDownSpeedY   = 0x000A0000; // 10.0 px/frame downward (crisp dive)
constexpr i32 kExitCarryVelX    = 0x00038000; // 3.5 px/frame smooth momentum carry-over on dash exit
constexpr i32 kMaxPlayerSepX    = 305;        // Max CPS-2 camera fighter separation
constexpr u32 kFallbackGravity  = 0x0000C000u;// Authentic Capcom +0.75 px/frame^2 downward gravity (00F064)

[[nodiscard]] u8 attack_mask_for(const PlayerInput& inp) noexcept {
    u8 m = 0u;
    if (inp.lp) m |= 0x01u;
    if (inp.mp) m |= 0x02u;
    if (inp.hp) m |= 0x04u;
    if (inp.lk) m |= 0x08u;
    if (inp.mk) m |= 0x10u;
    if (inp.hk) m |= 0x20u;
    return m;
}

[[nodiscard]] bool is_airborne_state(u8 air_state) noexcept {
    return air_state == 4u || air_state == 6u;
}

[[nodiscard]] bool is_facing_right(const MemoryBus& bus, u32 slot_base) noexcept {
    const u8 a3 = bus.read8(slot_base + kOffFacing);
    const u8 b4 = bus.read8(slot_base + kOffSpriteFlip);
    // Prefer Capcom's authoritative $A3 facing; fall back to $4B if $A3 is uninitialized in unit tests.
    return ((a3 != 0u ? a3 : b4) & 1u) != 0u;
}

void restore_gravity(MemoryBus& bus, u32 slot_base, AirDashSystem::PlayerState& ps) noexcept {
    const u32 grav = (ps.saved_acc_y != 0u) ? ps.saved_acc_y : kFallbackGravity;
    bus.write32(slot_base + kOffAccY, grav);
    ps.saved_acc_y = 0u;
}

[[nodiscard]] bool uses_back_dash_air_anim(u16 char_id) noexcept {
    switch (char_id) {
        case 0x0000u: // Wolverine
        case 0x0006u: // Rogue
        case 0x0008u: // Gambit
        case 0x000Au: // Sabretooth
        case 0x000Cu: // Juggernaut
        case 0x0012u: // Ryu
        case 0x0014u: // Ken
        case 0x0018u: // Dhalsim
        case 0x001Cu: // M. Bison
        case 0x001Eu: // Akuma
        case 0x0020u: // Charlie / Shadow
            return true;
        default:
            return false;
    }
}

// Stamp Capcom's official ground Dash animation (Bank 0x04, D1=0x00 Fwd / 0x02 Back;
// verified at recomp_part_10.cpp 012AF8 / 012B70) during Air Dash:
//   - M. Bison (0x1C): forward AND backward ground dash poses.
//   - Rogue, Ryu, Ken, Akuma, Wolverine, Gambit, Dhalsim, Sabretooth, Juggernaut, Charlie:
//     ONLY backward air dash uses Capcom's official ground backdash pose (forward stays untouched!).
void stamp_ground_dash_anim(
    MemoryBus& bus, u32 slot_base, u16 char_id, const AirDashSystem::PlayerState& ps, bool restore_jump) noexcept {
    if (!uses_back_dash_air_anim(char_id)) return;

    const bool is_back = (ps.dir_x != 0) && ((ps.dir_x > 0) != is_facing_right(bus, slot_base));
    if (char_id != 0x001Cu && !is_back) return;

    const u32 root = bus.read32(kRomAnimTable + static_cast<u32>(char_id) * 2u);
    if (root < 0x00010000u || root >= kRomLimit) return;

    const u32 bank_d0 = restore_jump ? 0x02u : 0x04u;
    const u32 anim_d1 = restore_jump ? 0x00u : (is_back ? 0x02u : 0x00u);

    const i16 bank_off = static_cast<i16>(bus.read16(root + bank_d0));
    const i32 bank_signed = static_cast<i32>(root) + static_cast<i32>(bank_off);
    if (bank_signed < 0x00010000 || bank_signed >= static_cast<i32>(kRomLimit)) return;
    const u32 bank = static_cast<u32>(bank_signed);

    const u16 seq_off = bus.read16(bank + anim_d1);
    const u32 seq = bank + static_cast<u32>(seq_off);
    if (seq < 0x00010000u || seq + 16u >= kRomLimit) return;

    struct AnimKf {
        u32 addr = 0u;
        u32 dur  = 1u;
    };
    std::array<AnimKf, 16> kfs{};
    std::size_t count = 0u;
    u32 total_dur = 0u;

    auto append_seq = [&](u32 seq_base, std::size_t max_add) noexcept {
        u32 p = seq_base;
        std::size_t added = 0u;
        while (count < kfs.size() && added < max_add && p + 16u < kRomLimit) {
            const u16 raw_dur = bus.read16(p + 2u);
            const u16 masked  = static_cast<u16>(raw_dur & 0x7FFFu);
            // Skip zero-duration or infinite-hold sentinels (e.g. Akuma 0x7000, Dhalsim 0x0000)
            // once we already have at least one valid keyframe.
            if (count > 0u && (masked == 0u || masked >= 0x1000u)) break;
            const u32 fdur = std::clamp<u32>(masked, 1u, 16u);
            kfs[count++] = {p, fdur};
            total_dur += fdur;
            ++added;
            p += 16u;
            if ((raw_dur & 0x8000u) != 0u || masked == 0u) break;
        }
    };

    if (restore_jump) {
        append_seq(seq, 16u);
    } else if (is_back && char_id == 0x0000u) {
        // Wolverine (0x00): in Bank 0x04 D1=0x02, kf[0] (0x210C86) and kf[1] (0x210CAC) are his
        // two true Capcom ground backdash poses; kf[2..7] reuse his Bank 0x02 jump-tumble frames
        // which caused spinning in mid-air. Play ONLY kf[0..1] cleanly across the back air dash!
        append_seq(seq, 2u);
    } else if (is_back && (char_id == 0x0012u || char_id == 0x0014u)) {
        // Ryu (0x12) & Ken (0x14): in Bank 0x04 D1=0x02, kf[0] is the ground crouch takeoff and
        // kf[1..2] (0x26A36A/0x26A390 for Ryu; 0x26DB2A/0x26DB50 for Ken) are their iconic
        // airborne back-hop poses. Skip ground crouch kf[0] and play kf[1..2] cleanly (6f + 6f)!
        append_seq(seq + 16u, 2u);
    } else {
        append_seq(seq, 16u);
    }
    if (count == 0u) return;

    std::size_t kf_idx = 0u;
    if (restore_jump) {
        kf_idx = (count > 1u) ? (count - 1u) : 0u;
    } else {
        const u32 dash_len = is_back
            ? static_cast<u32>(AirDashSystem::kBackFrames)
            : static_cast<u32>(AirDashSystem::kForwardFrames);
        // Scale proportionally across dash_len for multi-frame sequences whose duration differs
        // from dash_len (Wolverine 2kf=8f -> 6f+6f, Ryu/Ken 2kf=8f -> 6f+6f, Gambit 16f, Bison 18f,
        // Charlie 14f, Sabretooth 26f), while keeping exact 1:1 ROM timing for Rogue/Akuma/Dhalsim/Juggernaut.
        const bool force_scale = is_back && (char_id == 0x0000u || char_id == 0x0012u || char_id == 0x0014u);
        const u32 sample_t = (total_dur > dash_len || force_scale)
            ? ((static_cast<u32>(ps.elapsed) * total_dur) / std::max<u32>(1u, dash_len))
            : static_cast<u32>(ps.elapsed);
        u32 acc = 0u;
        kf_idx = count - 1u;
        for (std::size_t i = 0u; i < count; ++i) {
            if (sample_t < acc + kfs[i].dur) {
                kf_idx = i;
                break;
            }
            acc += kfs[i].dur;
        }
    }

    const u32 frame_addr = kfs[kf_idx].addr;
    const u32 spr_ptr = bus.read32(frame_addr + 4u);
    if (spr_ptr < 0x00010000u || spr_ptr >= kRomLimit) return;

    bus.write32(slot_base + kOffAnimCur, frame_addr);
    bus.write32(slot_base + kOffAnimNext, frame_addr);
    bus.write16(slot_base + kOffAnimTimer, restore_jump ? 0x0004u : 0x0010u);
    bus.write32(slot_base + kOffSpritePtr, spr_ptr);
}

} // namespace

void AirDashSystem::reset() noexcept {
    players_ = {};
}

bool AirDashSystem::has_native_air_dash(u16 char_id2) noexcept {
    // Storm (0x04) and Magneto (0x0E) have full native Capcom 8-way air dash and remain 100% excluded.
    // M. Bison (0x1C) receives the full 8-Way Universal Air Dash.
    // Rogue (0x06), Chun-Li (0x16), and Zero Chun-Li (0x24) keep their native Capcom Forward Air Dash
    // and gain Universal Back/Diagonal/Vertical Air Dash (without ground backflip somersault on Chun-Li).
    return char_id2 == 0x0004u || char_id2 == 0x000Eu;
}

void AirDashSystem::apply_burst_velocity(MemoryBus& bus, u32 slot_base, const PlayerState& ps) const noexcept {
    i32 vy = 0;
    const bool diagonal = (ps.dir_x != 0 && ps.dir_y != 0);
    // In CPS-2 XMVSF (00F060..00F082), Y increases DOWNWARD:
    //   dir_y > 0 (UP)   -> NEGATIVE vel_y
    //   dir_y < 0 (DOWN) -> POSITIVE vel_y
    if (diagonal) {
        vy = (ps.dir_y > 0) ? -kDiagSpeedY : kDiagSpeedY;
    } else if (ps.dir_y != 0) {
        vy = (ps.dir_y > 0) ? -kVertUpSpeedY : kVertDownSpeedY;
    }

    // Keep VelX/AccX zeroed during burst so Capcom's jump/super-jump air-control doesn't fight our PosX step!
    bus.write32(slot_base + kOffVelX, 0u);
    bus.write32(slot_base + kOffAccX, 0u);
    bus.write32(slot_base + kOffVelY, static_cast<u32>(vy));
    bus.write32(slot_base + kOffAccY, 0u);
}

namespace {

void step_horizontal_air_dash_pos(MemoryBus& bus, int p, const AirDashSystem::PlayerState& ps) noexcept {
    if (ps.dir_x == 0) return;
    const u32 slot_base = kAddrPointBase[static_cast<std::size_t>(p)];
    const u32 opp_base  = kAddrPointBase[static_cast<std::size_t>(1 - p)];
    const bool diagonal = (ps.dir_y != 0);
    const bool is_fwd   = is_facing_right(bus, slot_base) ? (ps.dir_x > 0) : (ps.dir_x < 0);
    const i32 step_mag  = diagonal ? kDiagStepPx : (is_fwd ? kFwdStepPx : kBackStepPx);

    const i32 cur_x = static_cast<i32>(static_cast<i16>(bus.read16(slot_base + kOffPosX)));
    i32 next_x = cur_x + static_cast<i32>(ps.dir_x) * step_mag;

    // Respect stage bounds (signed i16 world_x can be negative on left half of stages!),
    // opponent separation, AND Capcom's native camera wall envelope (sub_00EC88).
    i32 min_x = -0x0400;
    i32 max_x =  0x0600;
    if (bus.read8(opp_base + kOffActive) != 0u) {
        const i32 opp_x = static_cast<i32>(static_cast<i16>(bus.read16(opp_base + kOffPosX)));
        min_x = std::max(min_x, opp_x - kMaxPlayerSepX);
        max_x = std::min(max_x, opp_x + kMaxPlayerSepX);

        // Enforce aerial torso pushbox during forward air dashes at overlapping height
        // (e.g. j.LP -> j.LK -> j.MK -> Air Dash): stops cleanly in front of the opponent
        // instead of phasing through their body to their back, while still allowing
        // genuine high-altitude cross-ups when clearly above the opponent (|dy| >= 56 px)!
        const i32 cur_y = static_cast<i32>(static_cast<i16>(bus.read16(slot_base + kOffPosY)));
        const i32 opp_y = static_cast<i32>(static_cast<i16>(bus.read16(opp_base + kOffPosY)));
        constexpr i32 kAirPushboxX = 40;
        constexpr i32 kAirPushboxY = 56;
        if (std::abs(cur_y - opp_y) < kAirPushboxY) {
            if (ps.dir_x > 0 && cur_x <= opp_x && next_x > opp_x - kAirPushboxX) {
                next_x = std::max(cur_x, opp_x - kAirPushboxX);
            } else if (ps.dir_x < 0 && cur_x >= opp_x && next_x < opp_x + kAirPushboxX) {
                next_x = std::min(cur_x, opp_x + kAirPushboxX);
            }
        }
    }
    const u8 cam_layer = bus.read8(slot_base + kOffCamLayer);
    if (cam_layer != 0u) {
        const u32 cam_ptr = bus.read32(0x01E7ECu + static_cast<u32>(cam_layer));
        if (cam_ptr >= 0xFF0000u && cam_ptr < 0x01000000u) {
            const i32 cam_x = static_cast<i32>(static_cast<i16>(bus.read16(cam_ptr)));
            // Only enforce camera screen wall when fighter is already inside the live camera band
            if (cur_x >= cam_x + 0x0040 && cur_x <= cam_x + 0x01C0) {
                min_x = std::max(min_x, cam_x + 0x0055);
                max_x = std::min(max_x, cam_x + 0x01AB);
            }
        }
    }

    if (min_x <= max_x) {
        next_x = std::clamp(next_x, min_x, max_x);
    }
    // Guarantee we NEVER teleport opposite to the dash direction even if already beyond a soft bound
    if (ps.dir_x > 0 && next_x < cur_x) next_x = cur_x;
    if (ps.dir_x < 0 && next_x > cur_x) next_x = cur_x;
    bus.write16(slot_base + kOffPosX, static_cast<u16>(static_cast<i16>(next_x)));
    bus.write16(slot_base + kOffPosXFrac, 0u);
}

} // namespace

void AirDashSystem::pre_frame(MemoryBus& bus) noexcept {
    last_launch_mask_ = 0u;
    if (mode_ == AirDashMode::Off) return;

    const bool battle_live = (bus.read8(kAddrInGame) == 1u) && (bus.read16(kAddrBattleHudOn) != 0u) && (bus.read8(kAddrRoundState) == 0x08u);
    const bool super_freeze = (bus.read8(kAddrSuperFreeze) != 0u);

    for (int p = 0; p < 2; ++p) {
        auto& ps = players_[static_cast<std::size_t>(p)];
        if (ps.vfx_timer > 0u) --ps.vfx_timer;
        if (ps.tap_timer > 0u) --ps.tap_timer;

        const u32 slot_base = kAddrPointBase[static_cast<std::size_t>(p)];
        auto& inp = (p == 0) ? bus.input().p1 : bus.input().p2;

        const i8 cur_dir_x = static_cast<i8>((inp.right ? 1 : 0) - (inp.left ? 1 : 0));
        const i8 cur_dir_y = static_cast<i8>((inp.up ? 1 : 0) - (inp.down ? 1 : 0));
        const u8 cur_atk   = attack_mask_for(inp);
        const bool is_3p_macro = (inp.lp && inp.mp && inp.hp);
        // Air Dash button chord: strictly 3P (LP+MP+HP) OR LB (assist1 without assist2) — never 2 punches!
        const bool cur_dash_btn = is_3p_macro || (inp.assist1 && !inp.assist2);
        const bool rising_dash_btn = cur_dash_btn && (ps.prev_3p == 0u);
        const u8 rising_atk = static_cast<u8>(cur_atk & ~ps.prev_atk_mask);

        if (!battle_live || bus.read8(slot_base + kOffActive) == 0u) {
            if (ps.active_frames > 0u) restore_gravity(bus, slot_base, ps);
            ps.used = 0u;
            ps.active_frames = 0u;
            ps.elapsed = 0u;
            ps.prev_dir_x = cur_dir_x;
            ps.prev_dir_y = cur_dir_y;
            ps.prev_3p = cur_dash_btn ? 1u : 0u;
            ps.prev_atk_mask = cur_atk;
            continue;
        }

        const u16 char_id = bus.read16(slot_base + kOffCharId2);
        if (has_native_air_dash(char_id)) {
            ps.used = 0u;
            ps.active_frames = 0u;
            ps.prev_dir_x = cur_dir_x;
            ps.prev_dir_y = cur_dir_y;
            ps.prev_3p = cur_dash_btn ? 1u : 0u;
            ps.prev_atk_mask = cur_atk;
            continue;
        }

        const u8  air_state = bus.read8(slot_base + kOffAirState);
        const u8  action    = bus.read8(slot_base + kOffActionState);
        const u16 hurt      = bus.read16(slot_base + kOffHurtState);

        // Landing resets the 1-per-jump air dash quota immediately.
        if (air_state == 0u || air_state == 2u) {
            if (ps.active_frames > 0u) restore_gravity(bus, slot_base, ps);
            ps.used = 0u;
            ps.active_frames = 0u;
            ps.elapsed = 0u;
            ps.last_tap_dir = 0;
            ps.last_tap_dy = 0;
            ps.tap_timer = 0u;
            ps.prev_dir_x = cur_dir_x;
            ps.prev_dir_y = cur_dir_y;
            ps.prev_3p = cur_dash_btn ? 1u : 0u;
            ps.prev_atk_mask = cur_atk;
            continue;
        }

        if (super_freeze) {
            ps.prev_dir_x = cur_dir_x;
            ps.prev_dir_y = cur_dir_y;
            ps.prev_3p = 0u; // Allow fresh LB/PP trigger immediately when Super Freeze ends
            ps.prev_atk_mask = cur_atk;
            continue;
        }

        // Note: $06(A6) (hurt) is Capcom's authoritative stun/control word (0 = free control,
        // 4 = guard, 6 = hitstun/knockdown, 8 = thrown). Do NOT check $D5(A6) independently:
        // Capcom only reads $D5 inside the hurt handler (00D764) and leaves $D5 non-zero
        // after special hits until tag-out, which would permanently lock Air Dash!
        const bool stunned_or_special = (hurt != 0u ||
                                         action == 0x2Au || action == 0x1Eu ||
                                         action == 0x22u || action == 0x34u || action == 0x36u);

        // Active air dash burst management & attack-cancel check
        if (ps.active_frames > 0u) {
            if (stunned_or_special) {
                restore_gravity(bus, slot_base, ps);
                ps.active_frames = 0u;
                ps.elapsed = 0u;
            } else if (is_3p_macro) {
                // Swallow 3P macro hold (2v2 LB->3P or 3v3 LB release pulse) so LB air-dash NEVER
                // throws an accidental jumping Heavy Punch, AND STILL advance full horizontal/vertical
                // burst velocity & position on every frame (matching 3v3 air dash flight 1:1)!
                inp.lp = false;
                inp.mp = false;
                inp.hp = false;
                apply_burst_velocity(bus, slot_base, ps);
                step_horizontal_air_dash_pos(bus, p, ps);
                stamp_ground_dash_anim(bus, slot_base, char_id, ps, false);
                if ((ps.elapsed & 1u) == 0u) last_launch_mask_ |= static_cast<u8>(1u << p);
            } else if (ps.elapsed >= kCancelMinFrame && rising_atk != 0u) {
                // Cancel cleanly into ANY air normal/special (including j.LP!), resetting Capcom's
                // Magic Series chain level ($A7), attack flags ($64), and lockout ($147) so
                // sub_012F88 immediately accepts j.LP -> j.LK -> j.MP -> j.HP just like Magneto/Storm!
                const i32 carry = (ps.dir_x != 0) ? (ps.dir_x * kExitCarryVelX) : 0;
                bus.write32(slot_base + kOffVelX, static_cast<u32>(carry));
                bus.write8(slot_base + kOffAtkFlags, 0u);
                bus.write8(slot_base + kOffChainLevel, 0u);
                bus.write8(slot_base + kOffHitLatch, 0u);
                bus.write8(slot_base + kOffAtkLockout, 0u);
                restore_gravity(bus, slot_base, ps);
                ps.active_frames = 0u;
                ps.elapsed = 0u;
            } else {
                // Keep attack/chain flags clear during the dash so sub_012F88 never blocks follow-up j.LP!
                bus.write8(slot_base + kOffAtkFlags, 0u);
                bus.write8(slot_base + kOffChainLevel, 0u);
                bus.write8(slot_base + kOffAtkLockout, 0u);
                // Advance true horizontal air-dash PosX before M68k step (immune to jump/super-jump VelX clamp!)
                apply_burst_velocity(bus, slot_base, ps);
                step_horizontal_air_dash_pos(bus, p, ps);
                stamp_ground_dash_anim(bus, slot_base, char_id, ps, false);
                if ((ps.elapsed & 1u) == 0u) last_launch_mask_ |= static_cast<u8>(1u << p);
            }
            ps.prev_dir_x = cur_dir_x;
            ps.prev_dir_y = cur_dir_y;
            ps.prev_3p = cur_dash_btn ? 1u : 0u;
            ps.prev_atk_mask = attack_mask_for(inp);
            continue;
        }

        // Check new air dash trigger when airborne and eligible.
        // Strictly requires 3P (LP+MP+HP) or LB (assist1) — never triggers on directional double-tap!
        if (is_airborne_state(air_state) && !stunned_or_special && ps.used == 0u) {
            bool triggered = false;
            i8 trig_x = 0;
            i8 trig_y = 0;

            if (rising_dash_btn) {
                if (mode_ == AirDashMode::TwoWay) {
                    if (cur_dir_x != 0) {
                        triggered = true;
                        trig_x = cur_dir_x;
                        trig_y = 0;
                    }
                } else {
                    // 8-Way: any of the 8 directions, or neutral defaults to forward!
                    if (cur_dir_x != 0 || cur_dir_y != 0) {
                        triggered = true;
                        trig_x = cur_dir_x;
                        trig_y = cur_dir_y;
                    } else {
                        triggered = true;
                        trig_x = is_facing_right(bus, slot_base) ? 1 : -1;
                        trig_y = 0;
                    }
                }
            }

            // Rogue (0x06), Chun-Li (0x16), and Zero Chun-Li (0x24) have a native Capcom Forward Air Dash
            // (no back or diagonal air dash): preserve their native Forward/Neutral air dash untouched,
            // and grant Universal Air Dash for Backward, Diagonal, and Vertical directions!
            if (triggered && (char_id == 0x0006u || char_id == 0x0016u || char_id == 0x0024u)) {
                const bool is_fwd_only = (trig_y == 0) && (trig_x != 0) &&
                    ((trig_x > 0) == is_facing_right(bus, slot_base));
                if (is_fwd_only) {
                    triggered = false;
                }
            }

            if (triggered) {
                const bool is_back_only = (trig_y == 0) && (trig_x != 0) &&
                    ((trig_x > 0) != is_facing_right(bus, slot_base));
                ps.saved_acc_y   = bus.read32(slot_base + kOffAccY);
                if (ps.saved_acc_y == 0u) ps.saved_acc_y = kFallbackGravity;
                ps.used          = 1u;
                ps.dir_x         = trig_x;
                ps.dir_y         = trig_y;
                ps.active_frames = is_back_only ? kBackFrames : kForwardFrames;
                ps.elapsed       = 0u;
                // Trigger Capcom's native Super Jump sparkling cyan/blue particles ($24=0x38, $26=0x02)
                // across all 8 directions instead of hand-drawn white overlay streaks!
                ps.vfx_timer     = 0u;
                ps.vfx_x         = bus.read16(slot_base + kOffPosX);
                ps.vfx_y         = bus.read16(slot_base + kOffPosY);
                ps.vfx_dir_x     = trig_x;
                ps.vfx_dir_y     = trig_y;
                // MvC2 / Magneto / Storm Air-Dash-Cancel: if triggered during an air normal
                // (e.g. j.LP -> j.LK -> j.MP -> Dash), immediately cancel back to neutral Jump (0x06)
                // or Super Jump (0x1C) and clear Magic Series chain level ($A7), attack flags ($64),
                // hitstop ($85), and lockout ($147) so j.LP chains immediately after the dash!
                if (action == 0x24u || action == 0x26u) {
                    const u8 neutral_air = (bus.read8(slot_base + kOffSuperJumpFlag) != 0u) ? 0x1Cu : 0x06u;
                    bus.write8(slot_base + kOffPrevAction, action);
                    bus.write8(slot_base + kOffActionState, neutral_air);
                    bus.write16(slot_base + kOffSubState, 0x0002u);
                    bus.write8(slot_base + kOffAtkFlags, 0u);
                    bus.write8(slot_base + kOffChainLevel, 0u);
                    bus.write8(slot_base + kOffHitLatch, 0u);
                    bus.write8(slot_base + kOffHitstop, 0u);
                    bus.write8(slot_base + kOffAirChainFlag, 0u);
                    bus.write8(slot_base + kOffRecoveryFlag, 0u);
                    bus.write8(slot_base + kOffAtkLockout, 0u);
                }
                // Swallow punch inputs on the launch frame when triggered via LB/3P/PP so the
                // fighter performs a pure air dash without throwing an accidental j.HP!
                if (rising_dash_btn) {
                    inp.lp = false;
                    inp.mp = false;
                    inp.hp = false;
                }
                apply_burst_velocity(bus, slot_base, ps);
                step_horizontal_air_dash_pos(bus, p, ps);
                stamp_ground_dash_anim(bus, slot_base, char_id, ps, false);
                if ((ps.elapsed & 1u) == 0u) last_launch_mask_ |= static_cast<u8>(1u << p);
            }
        }

        ps.prev_dir_x = cur_dir_x;
        ps.prev_dir_y = cur_dir_y;
        ps.prev_3p = cur_dash_btn ? 1u : 0u;
        ps.prev_atk_mask = attack_mask_for(inp);
    }
}

void AirDashSystem::post_frame(MemoryBus& bus) noexcept {
    if (mode_ == AirDashMode::Off) return;
    if (bus.read8(kAddrInGame) != 1u || bus.read16(kAddrBattleHudOn) == 0u || bus.read8(kAddrRoundState) != 0x08u || bus.read8(kAddrSuperFreeze) != 0u) return;

    for (int p = 0; p < 2; ++p) {
        auto& ps = players_[static_cast<std::size_t>(p)];
        if (ps.active_frames == 0u) continue;

        const u32 slot_base = kAddrPointBase[static_cast<std::size_t>(p)];
        const u8  air_state = bus.read8(slot_base + kOffAirState);
        const u8  action    = bus.read8(slot_base + kOffActionState);
        const u16 hurt      = bus.read16(slot_base + kOffHurtState);

        // Stop early and restore gravity if landing, stunned, hitting ceiling, or dashing down into floor
        const i16 pos_y    = static_cast<i16>(bus.read16(slot_base + kOffPosY));
        const i16 ground_y = static_cast<i16>(bus.read16(slot_base + kOffGroundY));
        const bool hit_floor = (ps.dir_y < 0 && ground_y > 0 && pos_y + 8 >= ground_y);
        // Prevent upward or up-diagonal air dash from flying off the top of the screen
        const bool hit_ceiling = (ps.dir_y > 0 && pos_y <= ((ps.dir_x == 0) ? 64 : 52));

        if (!is_airborne_state(air_state) || hurt != 0u ||
            action == 0x2Au || action == 0x1Eu || action == 0x22u ||
            action == 0x34u || action == 0x36u || hit_floor || hit_ceiling) {
            if (hit_ceiling) {
                bus.write32(slot_base + kOffVelY, 0u);
            }
            restore_gravity(bus, slot_base, ps);
            ps.active_frames = 0u;
            ps.elapsed = 0u;
            continue;
        }

        // Maintain crisp zero-gravity burst velocity & official ground dash pose while active
        const u16 char_id = bus.read16(slot_base + kOffCharId2);
        apply_burst_velocity(bus, slot_base, ps);
        stamp_ground_dash_anim(bus, slot_base, char_id, ps, false);

        ++ps.elapsed;
        --ps.active_frames;
        if (ps.active_frames == 0u) {
            // Smooth exit: carry natural horizontal momentum into fall arc and RESTORE Capcom's native gravity!
            const i32 carry = (ps.dir_x != 0) ? (ps.dir_x * kExitCarryVelX) : 0;
            bus.write32(slot_base + kOffVelX, static_cast<u32>(carry));
            restore_gravity(bus, slot_base, ps);
            stamp_ground_dash_anim(bus, slot_base, char_id, ps, true);
        }
    }
}

bool AirDashSystem::needs_overlay() const noexcept {
    if (mode_ == AirDashMode::Off) return false;
    return players_[0].vfx_timer > 0u || players_[1].vfx_timer > 0u;
}

void AirDashSystem::render_overlay_rgba(
    const MemoryBus& bus,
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

    const auto blend_px = [&](int x, int y, u8 r, u8 g, u8 b, u8 a) noexcept {
        if (x < 0 || x >= canvas_w || y < 0 || y >= canvas_h || a == 0u) return;
        const std::size_t off = (static_cast<std::size_t>(y) * static_cast<std::size_t>(canvas_w) +
                                 static_cast<std::size_t>(x)) * 4u;
        const u32 sa = a;
        const u32 inv = 255u - sa;
        if (out_rgba[off + 3u] == 0u || a == 255u) {
            out_rgba[off + 0u] = r;
            out_rgba[off + 1u] = g;
            out_rgba[off + 2u] = b;
            out_rgba[off + 3u] = a;
        } else {
            out_rgba[off + 0u] = static_cast<u8>((r * sa + out_rgba[off + 0u] * inv) / 255u);
            out_rgba[off + 1u] = static_cast<u8>((g * sa + out_rgba[off + 1u] * inv) / 255u);
            out_rgba[off + 2u] = static_cast<u8>((b * sa + out_rgba[off + 2u] * inv) / 255u);
            out_rgba[off + 3u] = static_cast<u8>(std::min<u32>(255u, sa + (out_rgba[off + 3u] * inv) / 255u));
        }
    };

    const int ox = (canvas_w - 384) / 2;
    const i32 obj_xoffs = static_cast<i32>(bus.ppu().obj_x_offset() & 0x3FFu);
    const i32 obj_yoffs = static_cast<i32>(bus.ppu().obj_y_offset() & 0x3FFu);
    // CPS-2 OBJ space -> 384x224 viewport subtracts origin_x = 64, origin_y = 16
    const i32 xoffs = -obj_xoffs;
    const i32 yoffs = -obj_yoffs;

    struct DashFlashSpec {
        int dy_off;
        int trail_extra;
        double half_len;
        double max_half_h;
    };
    // Two bold, staggered tapered white/ice-blue streaks matching Capcom's ground dash flashes
    constexpr std::array<DashFlashSpec, 2> kFlashes = {{
        {-11, 8, 46.0, 3.8}, // Upper long flash streak (~92x8 px)
        {  2, 0, 34.0, 3.0}, // Lower shorter flash streak (~68x6 px)
    }};

    for (int p = 0; p < 2; ++p) {
        const auto& ps = players_[static_cast<std::size_t>(p)];
        if (ps.vfx_timer == 0u) continue;
        // Horizontal Forward/Back air dashes only (no flashes on diagonals or vertical)
        if (ps.vfx_dir_x == 0 || ps.vfx_dir_y != 0) continue;

        const u32 slot_base = kAddrPointBase[static_cast<std::size_t>(p)];
        const u8 layer = bus.read8(slot_base + ram::kOffCamLayer);
        const u32 cam_base = ram::camera_base_for_layer(layer);
        const i32 cam_x = static_cast<i32>(static_cast<i16>(bus.read16(cam_base + ram::kOffCamX)));
        const i32 cam_y = static_cast<i32>(static_cast<i16>(bus.read16(cam_base + ram::kOffCamY)));

        const int age = static_cast<int>(kVfxFrames - ps.vfx_timer);
        const double fade = std::clamp(1.0 - static_cast<double>(age) / static_cast<double>(kVfxFrames), 0.0, 1.0);
        const int dir = (ps.vfx_dir_x > 0) ? 1 : -1;

        // Exact CPS-2 world-to-screen projection anchored on the fighter's CURRENT position.
        // Forward air dashes stay in the tucked upright jump pose (upper back sits ~18 px higher),
        // while backward air dashes use the lower leaning backdash pose (~46 px above cur_y).
        const i32 cur_x = static_cast<i32>(static_cast<i16>(bus.read16(slot_base + kOffPosX)));
        const i32 cur_y = static_cast<i32>(static_cast<i16>(bus.read16(slot_base + kOffPosY)));
        const bool is_fwd_vfx = (dir > 0) == is_facing_right(bus, slot_base);
        const int body_x = ox + (cur_x - cam_x) + xoffs;
        const int body_y = (cur_y - cam_y) + yoffs - (is_fwd_vfx ? 64 : 46);

        for (const auto& fl : kFlashes) {
            const double half_len = fl.half_len + static_cast<double>(age) * 1.5;
            // Place the ENTIRE streak strictly behind the fighter:
            //   dir = +1 (dashing RIGHT) -> streak fully to the LEFT  of body_x
            //   dir = -1 (dashing LEFT)  -> streak fully to the RIGHT of body_x
            const int cx = body_x - dir * (kFlashTrailBasePx + static_cast<int>(half_len * 0.85) + fl.trail_extra);
            const int cy = body_y + fl.dy_off;
            const int rx = static_cast<int>(std::ceil(half_len));
            const int ry = static_cast<int>(std::ceil(fl.max_half_h)) + 1;

            for (int dy = -ry; dy <= ry; ++dy) {
                for (int dx = -rx; dx <= rx; ++dx) {
                    const double t = std::abs(static_cast<double>(dx)) / half_len;
                    if (t >= 1.0) continue;
                    // Sharp tapered spindle profile: pointed needle tips, smooth white core + ice-blue halo
                    const double profile = 1.0 - t * t;
                    const double local_h = fl.max_half_h * profile;
                    const double ady = std::abs(static_cast<double>(dy));
                    if (ady > local_h) continue;

                    const double core_h = local_h * 0.52;
                    const double tip_fade = std::clamp((1.0 - t) * 2.5, 0.25, 1.0);
                    if (ady <= core_h) {
                        const u8 a = static_cast<u8>(std::clamp(245.0 * fade * tip_fade, 0.0, 255.0));
                        blend_px(cx + dx, cy + dy, 255u, 255u, 255u, a);
                    } else {
                        const double edge_t = 1.0 - (ady - core_h) / std::max(0.25, local_h - core_h);
                        const u8 a = static_cast<u8>(std::clamp(195.0 * fade * tip_fade * edge_t, 0.0, 255.0));
                        blend_px(cx + dx, cy + dy, 136u, 206u, 255u, a);
                    }
                }
            }
        }
    }
}

AirDashSystem::Snapshot AirDashSystem::capture() const noexcept {
    Snapshot snap{};
    snap.mode = static_cast<u8>(mode_);
    snap.players = players_;
    return snap;
}

void AirDashSystem::restore(const Snapshot& snap) noexcept {
    mode_ = static_cast<AirDashMode>(snap.mode <= 2u ? snap.mode : 0u);
    players_ = snap.players;
}

} // namespace xmvsf::hal
