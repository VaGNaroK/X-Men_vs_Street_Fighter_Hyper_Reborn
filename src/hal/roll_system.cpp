#include "xmvsf/hal/roll_system.hpp"

#include <algorithm>
#include <array>
#include <cmath>

#include "xmvsf/hal/memory_bus.hpp"
#include "xmvsf/hal/xmvsf_ram_map.hpp"

namespace xmvsf::hal {

namespace {

// Verified CPS-2 Euro 961004 fighter RAM & ROM addresses (docs/DESCOBERTAS_RUNTIME_961004.md)
constexpr std::array<u32, 2> kAddrPointBase   = {0x00FF4000u, 0x00FF4400u};
constexpr std::array<u32, 2> kAddrPartnerBase = {0x00FF4800u, 0x00FF4C00u};
constexpr u32 kAddrSuperFreeze                = 0x00FF500Au; // byte != 0 during global Super Freeze
constexpr u32 kAddrRoundState                 = 0x00FF5000u; // -$3000(A5): 0x08 = active live fight (after READY... FIGHT!)
constexpr u32 kAddrInGame                     = 0x00FF5100u; // -$2F00(A5): 0 = Attract/Intro/Title, 1 = active human game
constexpr u32 kAddrBattleHudOn                = 0x00FFFA9Cu; // word != 0 when battle HUD is active

constexpr u32 kRomAnimTable                   = 0x0008A918u; // Universal animation root table (sub_010380)
constexpr u32 kRomBoxTable                    = 0x0008A9D6u; // Universal collision box table (sub_010380)
constexpr u32 kRomLimit                       = 0x00380000u; // 3.5 MB M68k program ROM ceiling

// Universal animation bank/index pairs verified on Euro 961004 (sub_00CFAC, sub_012CAA)
constexpr u32 kBankCrouch                     = 0x000Au;
constexpr u32 kAnimCrouchDown                 = 0x0008u; // Crouch transition (2-3 keyframes)
constexpr u32 kAnimCrouchPose                 = 0x000Au; // Crouch recovery pose
constexpr u32 kBankTechRoll                   = 0x0024u;
constexpr u32 kAnimRollBack                   = 0x0002u; // Ground Tech Roll Backward (30f)
constexpr u32 kAnimRollForward                = 0x0004u; // Ground Tech Roll Forward (30f)

// Verified fighter struct offsets
constexpr u32 kOffActive                      = 0x0000u; // byte
constexpr u32 kOffControl                     = 0x0006u; // word (0 = own control, !=0 = hit/reeling)
constexpr u32 kOffSubState                    = 0x0008u; // word ($08: action substate)
constexpr u32 kOffSubSubState                 = 0x000Au; // word ($0A: action sub-substate)
constexpr u32 kOffPosX                        = 0x000Cu; // word (i16 world X)
constexpr u32 kOffPosXFrac                    = 0x000Eu; // word
constexpr u32 kOffPosY                        = 0x0010u; // word (i16 world Y)
constexpr u32 kOffVelX                        = 0x0014u; // long (16.16)
constexpr u32 kOffAccX                        = 0x0018u; // long (16.16)
constexpr u32 kOffVelY                        = 0x001Cu; // long (16.16)
constexpr u32 kOffAccY                        = 0x0020u; // long (16.16)
constexpr u32 kOffCamLayer                    = 0x0030u; // byte: camera layer offset into 0x01E7EC
constexpr u32 kOffAnimCur                     = 0x0034u; // long ($34: current anim frame ptr)
constexpr u32 kOffAnimNext                    = 0x0038u; // long ($38: next anim frame ptr)
constexpr u32 kOffSpriteDepth                 = 0x0049u; // byte ($49: Capcom sprite sort bucket; 3=backmost behind projectiles)
constexpr u32 kOffAnimFlags                   = 0x003Cu; // word ($3C: frame flags)
constexpr u32 kOffAnimTimer                   = 0x003Eu; // word ($3E: frames remaining on current keyframe)
constexpr u32 kOffSpritePtr                   = 0x0040u; // long ($40: sprite pointer)
constexpr u32 kOffSpriteFlip                  = 0x004Bu; // byte: bit0 = 1 facing right (mirrors $A3)
constexpr u32 kOffHitstopWord                 = 0x004Eu; // word ($4E: hitstop counter)
constexpr u32 kOffCharId2                     = 0x0052u; // word (0x00..0x24 even)
constexpr u32 kOffAnimBank                    = 0x0060u; // byte ($60: current anim bank — checked by Storm/Magneto cape!)
constexpr u32 kOffAnimIdx                     = 0x0061u; // byte ($61: current anim index)
constexpr u32 kOffAnimMeta0                   = 0x0062u; // long ($62)
constexpr u32 kOffAnimMeta1                   = 0x0066u; // word ($66)
constexpr u32 kOffBoxTablePtr                 = 0x0068u; // long ($68)
constexpr u32 kOffAttackBox0                  = 0x0070u; // word
constexpr u32 kOffAttackBox1                  = 0x0072u; // word
constexpr u32 kOffHurtBox01                   = 0x0074u; // long ($74/$76: head+body hurtbox indices — sub_010FB4)
constexpr u32 kOffHurtBox23                   = 0x0078u; // long ($78/$7A: legs+extra hurtbox indices — sub_010FB4)
constexpr u32 kOffPushBox                     = 0x007Cu; // word (0 = disabled -> cross-through!)
constexpr u32 kOffCanBeHit                    = 0x0083u; // byte (0x00 = invincible, 0x80 = vulnerable)
constexpr u32 kOffHitstop                     = 0x0085u; // byte
constexpr u32 kOffActionState                 = 0x00A0u; // byte (00=idle, 02=walk, 0C=crouch, 24/26=guard)
constexpr u32 kOffActionSubFlag               = 0x00A2u; // byte (0xFF=idle, 0=walk fwd, 1=walk back — sub_01291E)
constexpr u32 kOffFacing                      = 0x00A3u; // byte: authoritative Capcom facing (1=right, 0=left)
constexpr u32 kOffPosture                     = 0x00A4u; // byte (0=stand, 2=crouch, 4=air, 6=down)
constexpr u32 kOffHitstun                     = 0x00D5u; // byte
constexpr u32 kOffInvulnFlag                  = 0x00F6u; // word (1 during tech roll in sub_012CAA)
constexpr u32 kOffNoPushTimer                 = 0x0105u; // byte: >0 skips pushbox collision in sub_0104D0 (0xFF4105/0xFF4505)
constexpr u32 kOffInvulnTimer                 = 0x0106u; // byte: Capcom native invulnerability timer (010792)
constexpr u32 kOffTechWindow                  = 0x0134u; // byte: Capcom native Ground Tech Roll window (0x78=open, 0xFF=armed per 013898)
constexpr u32 kOffHealth                      = 0x0210u; // word: current fighter HP (0 = KO)
constexpr u32 kOffSuperLevel                  = 0x0214u; // byte (0..3 Super stocks)
constexpr u32 kOffGroundY                     = 0x0254u; // word: stage ground Y coordinate

constexpr i32 kMaxPlayerSepX                  = 310;     // Keep within CPS-2 camera separation envelope

// Per-frame horizontal displacement (px/frame) across frames 1..26 (~137 px total)
constexpr std::array<i32, RollSystem::kTotalFrames> kRollStepPx = {
    3, 3, 4,                         // Frames 1..3  : crouch startup lean-in
    7, 7, 7, 7, 7, 7, 7, 7,          // Frames 4..11 : peak roll speed
    7, 7, 7, 7, 7, 7, 6, 6,          // Frames 12..19: sustained roll
    5, 4, 3, 2, 1, 1, 0              // Frames 20..26: punishable recovery deceleration
};

[[nodiscard]] bool is_facing_right(const MemoryBus& bus, u32 slot_base) noexcept {
    const u8 a3 = bus.read8(slot_base + kOffFacing);
    const u8 b4 = bus.read8(slot_base + kOffSpriteFlip);
    return ((a3 != 0u ? a3 : b4) & 1u) != 0u;
}

[[nodiscard]] bool is_grounded_posture(u8 posture) noexcept {
    return posture == 0u || posture == 2u;
}

[[nodiscard]] bool is_guard_action(u8 action) noexcept {
    return action == 0x24u || action == 0x26u;
}

[[nodiscard]] bool is_neutral_ground_action(u8 action) noexcept {
    // Standing Idle (0x00), Walk (0x02), Crouch-Down (0x0A), Crouching (0x0C),
    // Stand-Up (0x0E), Ground Dash/Run (0x14), Backdash (0x16)
    return action == 0x00u || action == 0x02u || action == 0x0Au ||
           action == 0x0Cu || action == 0x0Eu || action == 0x14u || action == 0x16u;
}

struct AnimSequenceInfo {
    u32 seq_addr = 0u;
    u16 kf_count = 0u;
};

[[nodiscard]] AnimSequenceInfo resolve_rom_anim(
    const MemoryBus& bus, u16 char_id2, u32 bank_d0, u32 anim_d1) noexcept {
    AnimSequenceInfo info{};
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
    while (count < 24u && p + 16u < kRomLimit) {
        const u16 dur = bus.read16(p + 2u);
        ++count;
        p += 16u;
        if ((dur & 0x8000u) != 0u || (dur & 0x7FFFu) == 0u) break;
    }

    info.seq_addr = seq;
    info.kf_count = count;
    return info;
}

void stamp_anim_keyframe(
    MemoryBus& bus, u32 slot_base, u32 seq_addr, u16 kf_idx) noexcept {
    if (seq_addr < 0x00010000u || seq_addr + static_cast<u32>(kf_idx) * 16u + 16u >= kRomLimit) {
        return;
    }
    const u32 frame_addr = seq_addr + static_cast<u32>(kf_idx) * 16u;
    const u32 spr_ptr    = bus.read32(frame_addr + 4u);
    if (spr_ptr < 0x00010000u || spr_ptr >= kRomLimit) return;

    // Pin $34/$38 to this exact roll keyframe AND hold $3E=0x10 so even if M68k advances
    // the animation pointer during step_frame(), it stays on the roll keyframe instead of
    // snapping back to standing Idle! Also clear $66 (Storm/Magneto detached cape).
    bus.write32(slot_base + kOffAnimCur, frame_addr);
    bus.write32(slot_base + kOffAnimNext, frame_addr);
    bus.write16(slot_base + kOffAnimTimer, 0x0010u);
    bus.write32(slot_base + kOffSpritePtr, spr_ptr);
    bus.write16(slot_base + kOffAnimMeta1, 0x0000u);
}

} // namespace

void RollSystem::reset() noexcept {
    players_ = {};
}

bool RollSystem::is_roll_eligible_char(u16 char_id2) noexcept {
    // All 18 playable fighters (0x00..0x24 even), excluding Boss Apocalypse (0x0010)
    return (char_id2 <= 0x0024u) && ((char_id2 & 1u) == 0u) && (char_id2 != 0x0010u);
}

void RollSystem::apply_roll_frame_to_bus(
    MemoryBus& bus, u32 slot_base, u32 opp_base, const PlayerState& ps) const noexcept {
    // 1. Keep fighter grounded in controlled Idle action (0x00) with $08=2 (post-init loop,
    //    never $08=0 which re-runs sub_01291E -> sub_010380 Standing Idle and overwrites the
    //    roll sprite!) and consistent $A4=0 posture so M68k never triggers crouch->stand reset.
    bus.write16(slot_base + kOffControl, 0u);
    bus.write16(slot_base + kOffSubState, 2u);
    bus.write16(slot_base + kOffSubSubState, 0u);
    bus.write8(slot_base + kOffActionState, 0x00u);
    bus.write8(slot_base + kOffActionSubFlag, 0xFFu);
    bus.write8(slot_base + kOffPosture, 0u);
    // Keep facing ($A3) and sprite flip ($4B) locked to the launch orientation during the spin
    // (frames 1..15) so crossing through never triggers a mid-roll Turn-Around overwrite;
    // once rising out of the roll (frames 16..26), face the opponent immediately so the fighter
    // never stands up with their back turned!
    u8 roll_face = (ps.is_forward != 0u) ? ((ps.dir_x > 0) ? 1u : 0u) : ((ps.dir_x > 0) ? 0u : 1u);
    if (ps.frame >= 16u && bus.read8(opp_base + kOffActive) != 0u) {
        const i16 opp_x = static_cast<i16>(bus.read16(opp_base + kOffPosX));
        if (ps.roll_x != opp_x) {
            roll_face = (ps.roll_x < opp_x) ? 1u : 0u;
        }
    }
    bus.write8(slot_base + kOffFacing, roll_face);
    bus.write8(slot_base + kOffSpriteFlip, static_cast<u8>((bus.read8(slot_base + kOffSpriteFlip) & 0xFEu) | roll_face));
    bus.write8(slot_base + kOffAnimBank, static_cast<u8>(kBankTechRoll));
    bus.write8(slot_base + kOffAnimIdx,
               ps.is_forward != 0u ? static_cast<u8>(kAnimRollForward) : static_cast<u8>(kAnimRollBack));
    bus.write8(slot_base + kOffHitstun, 0u);
    bus.write8(slot_base + kOffHitstop, 0u);
    bus.write16(slot_base + kOffHitstopWord, 0u);
    bus.write32(slot_base + kOffVelX, 0u);
    bus.write32(slot_base + kOffAccX, 0u);
    bus.write32(slot_base + kOffVelY, 0u);
    bus.write32(slot_base + kOffAccY, 0u);

    // 2. Clear attack boxes so no hitbox can leak during roll
    bus.write16(slot_base + kOffAttackBox0, 0u);
    bus.write16(slot_base + kOffAttackBox1, 0u);

    // 3. Enforce true Capcom strike & projectile i-frames:
    //    - Zero all 4 hurtbox indices ($74/$76/$78/$7A) verified in sub_010FB4 (010FB8..010FC8):
    //      when all 4 are 0, ALL melee hits AND projectiles (Hadouken, Yoga Fire, Optic Blast) pass cleanly through!
    //    - Set $106(A6) native invuln timer + $F6 flag, and cross-through ($105 > 0, $7C = 0)
    const bool invuln = (ps.frame >= 1u && ps.frame <= kInvulnEnd);
    bus.write8(slot_base + kOffCanBeHit, invuln ? 0x00u : 0x80u);
    bus.write16(slot_base + kOffInvulnFlag, invuln ? 1u : 0u);
    bus.write8(slot_base + kOffInvulnTimer, invuln ? 2u : 0u);
    if (invuln) {
        bus.write32(slot_base + kOffHurtBox01, 0u);
        bus.write32(slot_base + kOffHurtBox23, 0u);
    } else if (ps.frame == kInvulnEnd + 1u) {
        bus.write32(slot_base + kOffHurtBox01, ps.saved_hurt_74);
        bus.write32(slot_base + kOffHurtBox23, ps.saved_hurt_78);
    }

    // Keep cross-through active across the entire roll (1..kTotalFrames) so Capcom's pushbox
    // solver (sub_0104D0) never snaps/teleports the fighter abruptly mid-recovery.
    const bool cross_through = (ps.frame >= 1u && ps.frame <= kTotalFrames);
    bus.write16(slot_base + kOffPushBox, cross_through ? 0u : 4u);
    bus.write8(slot_base + kOffNoPushTimer, cross_through ? 2u : 0u);
    // Place rolling fighter in Capcom's backmost OBJ sort bucket ($49=3 -> sub_01DD82, lowest OBJ
    // indices) so Hadoken/projectiles and the opponent draw cleanly IN FRONT of the rolling fighter!
    if (cross_through) {
        bus.write8(slot_base + kOffSpriteDepth, 3u);
    }

    // 4. Advance horizontal world position from our authoritative ps.roll_x (immune to M68k
    //    snap/teleport spikes inside step_frame!) with smooth KOF deceleration & safe clamping.
    const std::size_t step_idx = static_cast<std::size_t>(
        std::clamp<int>(static_cast<int>(ps.frame) - 1, 0, static_cast<int>(kTotalFrames) - 1));
    const i32 step = kRollStepPx[step_idx] * static_cast<i32>(ps.dir_x);
    const i32 cur_x = static_cast<i32>(ps.roll_x);
    i32 next_x = cur_x + step;

    // CPS-2 XMVSF stages use signed i16 world_x centered around 0 (can be negative on the left half
    // of a stage, e.g. -200..+600!). Never clamp against a positive floor like 0x0028!
    i32 min_x = -0x0400;
    i32 max_x =  0x0600;
    if (bus.read8(opp_base + kOffActive) != 0u) {
        const i32 opp_x = static_cast<i32>(static_cast<i16>(bus.read16(opp_base + kOffPosX)));
        min_x = std::max(min_x, opp_x - kMaxPlayerSepX);
        max_x = std::min(max_x, opp_x + kMaxPlayerSepX);
    }
    const u8 cam_layer = bus.read8(slot_base + kOffCamLayer);
    if (cam_layer != 0u) {
        const u32 cam_ptr = bus.read32(0x01E7ECu + static_cast<u32>(cam_layer));
        if (cam_ptr >= 0xFF0000u && cam_ptr < 0x01000000u) {
            const i32 cam_x = static_cast<i32>(static_cast<i16>(bus.read16(cam_ptr)));
            if (cur_x >= cam_x + 0x0040 && cur_x <= cam_x + 0x01C0) {
                min_x = std::max(min_x, cam_x + 0x0055);
                max_x = std::min(max_x, cam_x + 0x01AB);
            }
        }
    }
    if (min_x <= max_x) {
        next_x = std::clamp(next_x, min_x, max_x);
    }
    // Never snap backwards opposite to the roll direction
    if (ps.dir_x > 0 && next_x < cur_x) next_x = cur_x;
    if (ps.dir_x < 0 && next_x > cur_x) next_x = cur_x;

    bus.write16(slot_base + kOffPosX, static_cast<u16>(static_cast<i16>(next_x)));
    bus.write16(slot_base + kOffPosXFrac, 0u);

    // 5. Two-stage authentic Capcom animation (crouch -> roll -> stand up seamlessly):
    //    Stage 1 (frames 1..3)  : Crouch-down transition (Bank 0x0A, D1=0x08)
    //    Stage 2 (frames 4..26) : Native Tech Roll (Bank 0x24, D1=0x04 Fwd / D1=0x02 Back),
    //                             whose final keyframes already stand the fighter up into Idle!
    if (ps.frame <= kCrouchStartupEnd) {
        if (ps.crouch_seq_addr != 0u && ps.crouch_kf_count > 0u) {
            const u16 kf = static_cast<u16>(
                (static_cast<u32>(ps.frame - 1u) * static_cast<u32>(ps.crouch_kf_count)) /
                static_cast<u32>(kCrouchStartupEnd));
            stamp_anim_keyframe(bus, slot_base, ps.crouch_seq_addr,
                                static_cast<u16>(std::min<u16>(kf, static_cast<u16>(ps.crouch_kf_count - 1u))));
        }
    } else if (ps.roll_seq_addr != 0u && ps.roll_kf_count > 0u) {
        const u32 roll_span = static_cast<u32>(kRollAnimEnd - kCrouchStartupEnd);
        const u32 rel = static_cast<u32>(ps.frame - kCrouchStartupEnd - 1u);
        const u16 kf = static_cast<u16>((rel * static_cast<u32>(ps.roll_kf_count)) / roll_span);
        stamp_anim_keyframe(bus, slot_base, ps.roll_seq_addr,
                            static_cast<u16>(std::min<u16>(kf, static_cast<u16>(ps.roll_kf_count - 1u))));
    }
}

void RollSystem::pre_frame(MemoryBus& bus) noexcept {
    if (mode_ == RollMode::Off) return;

    // Gate on active human game (0xFF5100 == 1) + live fighting round (0xFF5000 == 0x08),
    // never affecting Opening Intro / Attract Demo fighters, and NOT 0xFFFA9C (hidden during Supers).
    const bool battle_live = (bus.read8(kAddrInGame) == 1u) && (bus.read8(kAddrRoundState) == 0x08u);
    if (!battle_live) {
        reset();
        return;
    }

    const bool super_freeze = (bus.read8(kAddrSuperFreeze) != 0u);

    for (int p = 0; p < 2; ++p) {
        auto& ps = players_[static_cast<std::size_t>(p)];
        const u32 slot_base = kAddrPointBase[static_cast<std::size_t>(p)];
        const u32 opp_base  = kAddrPointBase[static_cast<std::size_t>(1 - p)];
        const u32 part_base = kAddrPartnerBase[static_cast<std::size_t>(p)];

        if (ps.vfx_timer > 0u && !super_freeze) --ps.vfx_timer;
        if (ps.cooldown > 0u && !super_freeze)  --ps.cooldown;
        if (ps.lp_recent > 0u) --ps.lp_recent;
        if (ps.mp_recent > 0u) --ps.mp_recent;

        PlayerInput& inp = (p == 0) ? bus.input().p1 : bus.input().p2;
        const bool lp_now = inp.lp;
        const bool mp_now = inp.mp;
        const bool hp_now = inp.hp;
        const bool lp_rising = lp_now && (ps.prev_lp == 0u);
        const bool mp_rising = mp_now && (ps.prev_mp == 0u);
        ps.prev_lp = lp_now ? 1u : 0u;
        ps.prev_mp = mp_now ? 1u : 0u;

        // Clear swallow once both LP and MP are released
        if (ps.swallow_lp_mp != 0u && !lp_now && !mp_now) {
            ps.swallow_lp_mp = 0u;
        }

        if (bus.read8(slot_base + kOffActive) == 0u) {
            ps.active = 0u;
            ps.frame = 0u;
            continue;
        }

        // If roll is already active: advance frame (pause during Super Freeze) and swallow all inputs
        if (ps.active != 0u) {
            inp.lp = false; inp.mp = false; inp.hp = false;
            inp.lk = false; inp.mk = false; inp.hk = false;
            inp.up = false; inp.down = false; inp.left = false; inp.right = false;

            if (!super_freeze) {
                ++ps.frame;
                if (ps.frame > kTotalFrames) {
                    // Roll completed: replicate Capcom's sub_01291E Idle reset cleanly!
                    ps.active = 0u;
                    ps.frame = 0u;
                    ps.cooldown = kCooldownFrames;
                    ps.swallow_lp_mp = 0u;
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
                    bus.write16(slot_base + kOffPushBox, 4u);
                    bus.write8(slot_base + kOffNoPushTimer, 0u);
                    bus.write8(slot_base + kOffCanBeHit, 0x80u);
                    bus.write16(slot_base + kOffInvulnFlag, 0u);
                    bus.write8(slot_base + kOffInvulnTimer, 0u);
                    bus.write32(slot_base + kOffHurtBox01, ps.saved_hurt_74);
                    bus.write32(slot_base + kOffHurtBox23, ps.saved_hurt_78);
                    bus.write8(slot_base + kOffSpriteDepth, ps.saved_depth_49);

                    // Load authentic standing Idle animation (Bank 0x00, D1=0x00) so a roll
                    // started from Walking never resumes the Walk animation/velocity loop!
                    const u16 cid2 = bus.read16(slot_base + kOffCharId2);
                    const auto idle_info = resolve_rom_anim(bus, cid2, 0x0000u, 0x0000u);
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
                        if (ps.saved_sprite_ptr >= 0x00010000u && ps.saved_sprite_ptr < kRomLimit) {
                            bus.write32(slot_base + kOffSpritePtr, ps.saved_sprite_ptr);
                        }
                        bus.write16(slot_base + kOffAnimTimer,
                                    (ps.saved_anim_timer > 0u && ps.saved_anim_timer < 60u) ? ps.saved_anim_timer : 1u);
                    }

                    if (bus.read8(opp_base + kOffActive) != 0u) {
                        const i16 my_x  = static_cast<i16>(bus.read16(slot_base + kOffPosX));
                        const i16 opp_x = static_cast<i16>(bus.read16(opp_base + kOffPosX));
                        if (my_x != opp_x) {
                            const u8 face_bit = (my_x < opp_x) ? 1u : 0u;
                            // Synchronize BOTH Capcom's authoritative facing ($A3) AND sprite flip ($4B)
                            // so Air Dash, Assist spawn, and native moves never see inverted facing!
                            bus.write8(slot_base + kOffFacing, face_bit);
                            const u8 flip = static_cast<u8>((bus.read8(slot_base + kOffSpriteFlip) & 0xFEu) | face_bit);
                            bus.write8(slot_base + kOffSpriteFlip, flip);
                        }
                    }
                    continue;
                }
                apply_roll_frame_to_bus(bus, slot_base, opp_base, ps);
                ps.roll_x = static_cast<i16>(bus.read16(slot_base + kOffPosX));
            }
            continue;
        }

        // Keep swallowing held LP/MP immediately after roll ends to prevent stray punches
        if (ps.swallow_lp_mp != 0u) {
            inp.lp = false;
            inp.mp = false;
        }

        const u16 char_id2 = bus.read16(slot_base + kOffCharId2);
        if (!is_roll_eligible_char(char_id2)) continue;

        // Track 6-frame simultaneous LP+MP window (strictly WITHOUT HP so LB/3P Dash stays intact!)
        if (lp_rising && !hp_now) ps.lp_recent = kSimultaneousWindow;
        if (mp_rising && !hp_now) ps.mp_recent = kSimultaneousWindow;

        const bool pair_triggered =
            !hp_now &&
            ((lp_now && mp_now && (lp_rising || mp_rising)) ||
             (lp_rising && ps.mp_recent > 0u) ||
             (mp_rising && ps.lp_recent > 0u));

        // Native Capcom Ground Tech Hit (Ukemi) shortcut on LP+MP:
        // Accepts BOTH tap (pair_triggered) AND held LP+MP (without HP), including during throws
        // ($06==0x0008, where Capcom explicitly opens $134=0x78 at 0133AA!) and Super Freeze!
        // Writing $134(A6)=0xFF (identical to 013898: ST $134(A6)) never interrupts active grabs:
        // Capcom's own M68k engine only consumes $134 on floor impact if the knockdown is techable.
        const u8 posture     = bus.read8(slot_base + kOffPosture);
        const u8 tech_win    = bus.read8(slot_base + kOffTechWindow);
        const u16 ctrl       = bus.read16(slot_base + kOffControl);
        const bool falling_or_down = (ctrl != 0u) || (posture == 4u) || (posture == 6u);
        const bool tech_pair = !hp_now && (pair_triggered || (lp_now && mp_now));
        if (tech_pair && falling_or_down && tech_win > 0u && tech_win < 0x80u &&
            bus.read16(slot_base + kOffHealth) > 0u) {
            bus.write8(slot_base + kOffTechWindow, 0xFFu);
            inp.lp = false;
            inp.mp = false;
            ps.swallow_lp_mp = 1u;
            ps.lp_recent = 0u;
            ps.mp_recent = 0u;
            continue;
        }

        if (super_freeze || ps.cooldown > 0u) continue;
        if (!pair_triggered) continue;

        if (!is_grounded_posture(posture)) continue;

        // Never cancel an active Throw / Command Grab (e.g. Wolverine mounted head-claw throw
        // where player mashes punches while $A0=0x28 or mounted above ground_y!).
        if (bus.read8(opp_base + kOffActive) != 0u) {
            const u16 opp_ctrl = bus.read16(opp_base + kOffControl);
            if (opp_ctrl == 0x0008u || opp_ctrl == 0x0004u) continue;
        }
        const i16 pos_y    = static_cast<i16>(bus.read16(slot_base + kOffPosY));
        const i16 ground_y = static_cast<i16>(bus.read16(slot_base + kOffGroundY));
        if (ground_y > 0 && pos_y + 4 < ground_y) continue;

        const u8 action = bus.read8(slot_base + kOffActionState);

        const bool in_guard = is_guard_action(action) || (ctrl == 4u);
        bool launch = false;
        bool guard_cancel = false;

        if (in_guard) {
            // RF-04: Guard Cancel Roll (blocks normal, special, OR Hyper Combo) costs 1 Super stock
            if (mode_ == RollMode::KofGuard) {
                const u8 stocks = bus.read8(slot_base + kOffSuperLevel);
                if (stocks >= 1u) {
                    const u8 next_stocks = static_cast<u8>(stocks - 1u);
                    bus.write8(slot_base + kOffSuperLevel, next_stocks);
                    bus.write8(part_base + kOffSuperLevel, next_stocks);
                    bus.write8(slot_base + kOffHitstop, 0u);
                    bus.write8(slot_base + kOffHitstun, 0u);
                    launch = true;
                    guard_cancel = true;
                }
            }
        } else if (ctrl == 0u) {
            // Allow all neutral/movement ground states AND early startup cancel (action 0x28)
            // when LP & MP were pressed 1..5 frames apart on a gamepad!
            const bool recent_stagger =
                (ps.lp_recent > 0u || ps.mp_recent > 0u) && (lp_now || mp_now);
            if (is_neutral_ground_action(action) || (action == 0x28u && recent_stagger)) {
                launch = true;
            }
        }

        if (!launch) continue;

        // Swallow LP+MP completely so zero stray punches or accidental dashes leak to M68k!
        inp.lp = false;
        inp.mp = false;
        ps.swallow_lp_mp = 1u;
        ps.lp_recent = 0u;
        ps.mp_recent = 0u;

        // Determine Roll direction: Back + LP+MP -> Back Roll; Neutral or Forward + LP+MP -> Forward Roll
        const bool facing_right = is_facing_right(bus, slot_base);
        const i8 input_dx = static_cast<i8>((inp.right ? 1 : 0) - (inp.left ? 1 : 0));
        const bool holding_back =
            (input_dx != 0) && ((facing_right && input_dx < 0) || (!facing_right && input_dx > 0));

        ps.active          = 1u;
        ps.frame           = 1u;
        ps.is_forward      = holding_back ? 0u : 1u;
        ps.dir_x           = holding_back ? (facing_right ? -1 : 1) : (facing_right ? 1 : -1);
        ps.is_guard_cancel = guard_cancel ? 1u : 0u;
        ps.roll_x          = static_cast<i16>(bus.read16(slot_base + kOffPosX));

        // Resolve authentic ROM animations for this fighter (Bank 0x0A crouch -> Bank 0x24 tech roll)
        const auto crouch_info  = resolve_rom_anim(bus, char_id2, kBankCrouch, kAnimCrouchDown);
        const auto recover_info = resolve_rom_anim(bus, char_id2, kBankCrouch, kAnimCrouchPose);
        const auto roll_info    = resolve_rom_anim(
            bus, char_id2, kBankTechRoll,
            ps.is_forward != 0u ? kAnimRollForward : kAnimRollBack);

        ps.crouch_seq_addr  = crouch_info.seq_addr;
        ps.crouch_kf_count  = crouch_info.kf_count;
        ps.recover_seq_addr = recover_info.seq_addr;
        ps.roll_seq_addr    = roll_info.seq_addr;
        ps.roll_kf_count    = roll_info.kf_count;
        ps.box_table_addr   = bus.read32(kRomBoxTable + static_cast<u32>(char_id2) * 2u);
        ps.saved_sprite_ptr = bus.read32(slot_base + kOffSpritePtr);
        ps.saved_anim_timer = bus.read16(slot_base + kOffAnimTimer);
        ps.saved_hurt_74    = bus.read32(slot_base + kOffHurtBox01);
        ps.saved_hurt_78    = bus.read32(slot_base + kOffHurtBox23);
        ps.saved_depth_49   = bus.read8(slot_base + kOffSpriteDepth);

        // Output-only KOF visual flash/trail VFX
        ps.vfx_timer = kVfxFrames;
        ps.vfx_guard = guard_cancel ? 1u : 0u;
        ps.vfx_x     = bus.read16(slot_base + kOffPosX);
        ps.vfx_y     = bus.read16(slot_base + kOffPosY);
        ps.vfx_dir_x = ps.dir_x;

        // Strip directional inputs on launch frame too
        inp.up = false; inp.down = false; inp.left = false; inp.right = false;

        apply_roll_frame_to_bus(bus, slot_base, opp_base, ps);
        ps.roll_x = static_cast<i16>(bus.read16(slot_base + kOffPosX));
    }
}

void RollSystem::post_frame(MemoryBus& bus) noexcept {
    if (mode_ == RollMode::Off) return;
    if (bus.read8(kAddrInGame) != 1u || bus.read8(kAddrRoundState) != 0x08u) return;

    for (int p = 0; p < 2; ++p) {
        const auto& ps = players_[static_cast<std::size_t>(p)];
        if (ps.active == 0u) continue;

        const u32 slot_base = kAddrPointBase[static_cast<std::size_t>(p)];
        if (bus.read8(slot_base + kOffActive) == 0u) continue;

        // Enforce authoritative Roll world X after M68k step so no residual M68k push/snap
        // can ever teleport the rolling fighter across the screen!
        bus.write16(slot_base + kOffPosX, static_cast<u16>(ps.roll_x));
        bus.write16(slot_base + kOffPosXFrac, 0u);
        bus.write8(slot_base + kOffHitstop, 0u);
        bus.write16(slot_base + kOffHitstopWord, 0u);

        // Re-assert invulnerability ($74..$7B hurtboxes = 0 per sub_010FB4, $106 > 0) and cross-through after M68k step
        const bool invuln = (ps.frame >= 1u && ps.frame <= kInvulnEnd);
        bus.write8(slot_base + kOffCanBeHit, invuln ? 0x00u : 0x80u);
        bus.write16(slot_base + kOffInvulnFlag, invuln ? 1u : 0u);
        bus.write8(slot_base + kOffInvulnTimer, invuln ? 2u : 0u);
        if (invuln) {
            bus.write32(slot_base + kOffHurtBox01, 0u);
            bus.write32(slot_base + kOffHurtBox23, 0u);
        }
        if (ps.frame >= 1u && ps.frame <= kTotalFrames) {
            bus.write16(slot_base + kOffPushBox, 0u);
            bus.write8(slot_base + kOffNoPushTimer, 2u);
            bus.write8(slot_base + kOffSpriteDepth, 3u);
        }
        bus.write16(slot_base + kOffAttackBox0, 0u);
        bus.write16(slot_base + kOffAttackBox1, 0u);
    }
}

bool RollSystem::needs_overlay() const noexcept {
    if (mode_ == RollMode::Off) return false;
    return players_[0].vfx_timer > 0u || players_[1].vfx_timer > 0u;
}

void RollSystem::render_overlay_rgba(
    const MemoryBus& bus,
    int canvas_w,
    int canvas_h,
    std::vector<u8>& out_rgba,
    bool clear_canvas) const {
    if (canvas_w <= 0 || canvas_h <= 0) return;
    const std::size_t bytes = static_cast<std::size_t>(canvas_w) * static_cast<std::size_t>(canvas_h) * 4u;
    if (out_rgba.size() != bytes) {
        out_rgba.assign(bytes, 0u);
    } else if (clear_canvas) {
        std::fill(out_rgba.begin(), out_rgba.end(), 0u);
    }
    if (!needs_overlay()) return;

    auto plot = [&](int x, int y, u8 r, u8 g, u8 b, u8 a) {
        if (x < 0 || x >= canvas_w || y < 0 || y >= canvas_h) return;
        const std::size_t idx = (static_cast<std::size_t>(y) * static_cast<std::size_t>(canvas_w) +
                                 static_cast<std::size_t>(x)) * 4u;
        const u32 inv_a = 255u - static_cast<u32>(a);
        out_rgba[idx + 0u] = static_cast<u8>((static_cast<u32>(r) * a + out_rgba[idx + 0u] * inv_a) / 255u);
        out_rgba[idx + 1u] = static_cast<u8>((static_cast<u32>(g) * a + out_rgba[idx + 1u] * inv_a) / 255u);
        out_rgba[idx + 2u] = static_cast<u8>((static_cast<u32>(b) * a + out_rgba[idx + 2u] * inv_a) / 255u);
        out_rgba[idx + 3u] = static_cast<u8>(std::min<u32>(255u, out_rgba[idx + 3u] + a));
    };

    const int obj_x_off = static_cast<int>(bus.ppu().obj_x_offset());
    const int obj_y_off = static_cast<int>(bus.ppu().obj_y_offset());

    for (int p = 0; p < 2; ++p) {
        const auto& ps = players_[static_cast<std::size_t>(p)];
        if (ps.vfx_timer == 0u) continue;

        const u32 slot_base = kAddrPointBase[static_cast<std::size_t>(p)];
        const u32 cam_rec = ram::camera_base_for_layer(bus.read8(slot_base + ram::kOffCamLayer));
        const i16 cam_x = static_cast<i16>(bus.read16(cam_rec + ram::kOffCamX));
        const i16 cam_y = static_cast<i16>(bus.read16(cam_rec + ram::kOffCamY));
        const i16 cur_x = (ps.active != 0u)
            ? static_cast<i16>(bus.read16(slot_base + kOffPosX))
            : static_cast<i16>(ps.vfx_x);
        const i16 cur_y = (ps.active != 0u)
            ? static_cast<i16>(bus.read16(slot_base + kOffPosY))
            : static_cast<i16>(ps.vfx_y);

        const int sx = (static_cast<int>(cur_x) - static_cast<int>(cam_x)) - obj_x_off;
        const int sy = (224 - (static_cast<int>(cur_y) - static_cast<int>(cam_y))) - obj_y_off - 24;

        const int age = static_cast<int>(kVfxFrames - ps.vfx_timer);
        const u8 alpha = static_cast<u8>(std::clamp(200 - age * 10, 28, 200));

        // KOF cyan for normal roll, bright gold-white for Guard Cancel Roll
        const u8 cr = (ps.vfx_guard != 0u) ? 255u : 70u;
        const u8 cg = (ps.vfx_guard != 0u) ? 220u : 225u;
        const u8 cb = (ps.vfx_guard != 0u) ? 90u  : 255u;

        // Draw 3 crisp horizontal speed-trail streaks behind the rolling fighter
        const int dir = (ps.vfx_dir_x >= 0) ? 1 : -1;
        for (int lane = -1; lane <= 1; ++lane) {
            const int ly = sy + lane * 9;
            const int len = 18 + (1 - std::abs(lane)) * 10;
            for (int t = 4; t < len; ++t) {
                const int px = sx - dir * t;
                const u8 fade = static_cast<u8>((static_cast<int>(alpha) * (len - t)) / len);
                plot(px, ly, cr, cg, cb, fade);
                plot(px, ly + 1, 255u, 255u, 255u, static_cast<u8>(fade / 2u));
            }
        }
    }
}

RollSystem::Snapshot RollSystem::capture() const noexcept {
    Snapshot s{};
    s.mode = static_cast<u8>(mode_);
    s.players = players_;
    return s;
}

void RollSystem::restore(const Snapshot& snap) noexcept {
    mode_ = static_cast<RollMode>(snap.mode);
    players_ = snap.players;
}

} // namespace xmvsf::hal
