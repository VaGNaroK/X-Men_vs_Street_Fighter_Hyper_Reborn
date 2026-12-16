#include "xmvsf/hal/roll_system.hpp"

#include <algorithm>
#include <array>
#include <cmath>

#include "xmvsf/hal/arcade_text.hpp"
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
constexpr u32 kOffPosY                        = 0x0010u; // word (i16 world Y; larger = closer to floor, $254 = floor)
constexpr u32 kOffPosYFrac                    = 0x0012u; // word (fractional PosY cleared on landing in sub_01252A)
constexpr u32 kOffVelX                        = 0x0014u; // long (16.16)
constexpr u32 kOffAccX                        = 0x0018u; // long (16.16)
constexpr u32 kOffVelY                        = 0x001Cu; // long (16.16: negative = up, positive = falling down)
constexpr u32 kOffAccY                        = 0x0020u; // long (16.16)
constexpr u32 kOffAnimCur                     = 0x0034u; // long ($34: current anim frame ptr)
constexpr u32 kOffAnimNext                    = 0x0038u; // long ($38: next anim frame ptr)
constexpr u32 kOffAnimFlags                   = 0x003Cu; // word ($3C: frame flags)
constexpr u32 kOffAnimTimer                   = 0x003Eu; // word ($3E: frames remaining on current keyframe)
constexpr u32 kOffSpritePtr                   = 0x0040u; // long ($40: sprite pointer)
constexpr u32 kOffFacing                      = 0x004Bu; // byte: bit0 = 1 facing right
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
constexpr u32 kOffPosture                     = 0x00A4u; // byte (0=stand, 2=crouch, 4=air, 6=down)
constexpr u32 kOffAirFlagAA                   = 0x00AAu; // byte (cleared on landing in sub_01252A)
constexpr u32 kOffHitstun                     = 0x00D5u; // byte
constexpr u32 kOffInvulnFlag                  = 0x00F6u; // word (1 during tech roll in sub_012CAA)
constexpr u32 kOffNoPushTimer                 = 0x0105u; // byte: >0 skips pushbox collision in sub_0104D0 (0xFF4105/0xFF4505)
constexpr u32 kOffInvulnTimer                 = 0x0106u; // byte: Capcom native invulnerability timer (010792)
constexpr u32 kOffTechWindow                  = 0x0134u; // byte: Capcom native Ground Tech Roll window
constexpr u32 kOffUntechable                  = 0x0141u; // byte: Capcom knockdown bounce/hard-KD flag
constexpr u32 kOffKnockdownTimer              = 0x0142u; // word: Capcom knockdown ground-bounce timer ($142(A6))
constexpr u32 kOffAirFlag145                  = 0x0145u; // byte (cleared on landing in sub_01252A)
constexpr u32 kOffHealth                      = 0x0210u; // word: current fighter HP (0 = KO)
constexpr u32 kOffSuperLevel                  = 0x0214u; // byte (0..3 Super stocks)
constexpr u32 kOffFloorY                      = 0x0254u; // word: exact stage floor Y verified in sub_01252A ($254(A6))

constexpr i32 kMaxPlayerSepX                  = 310;     // Keep within CPS-2 camera separation envelope

// Per-frame horizontal displacement (px/frame) across frames 1..26 (~137 px total)
constexpr std::array<i32, RollSystem::kTotalFrames> kRollStepPx = {
    3, 3, 4,                         // Frames 1..3  : crouch startup lean-in
    7, 7, 7, 7, 7, 7, 7, 7,          // Frames 4..11 : peak roll speed
    7, 7, 7, 7, 7, 7, 6, 6,          // Frames 12..19: sustained roll
    5, 4, 3, 2, 1, 1, 0              // Frames 20..26: punishable recovery deceleration
};

// Per-frame horizontal displacement (px/frame) for Ground Tech Roll (Ukemi) across frames 1..22 (~116 px)
constexpr std::array<i32, RollSystem::kTechTotalFrames> kTechRollStepPx = {
    8, 8, 8, 7, 7, 7, 7, 6,          // Frames 1..8  : immediate crisp escape burst off the floor
    6, 6, 6, 5, 5, 5, 4, 4,          // Frames 9..16 : sustained roll
    3, 3, 2, 1, 1, 0                 // Frames 17..22: stand-up recovery
};

[[nodiscard]] bool is_grab_victim_control(u16 ctrl) noexcept {
    // Verified L_00C4BC..L_00C4CA: 0x0004 / 0x0008 = active Throw / Command Grab victim lock
    return ctrl == 0x0004u || ctrl == 0x0008u;
}

[[nodiscard]] bool is_facing_right(const MemoryBus& bus, u32 slot_base) noexcept {
    return (bus.read8(slot_base + kOffFacing) & 1u) != 0u;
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

    // ONLY update $3E (hold timer so sub_001AC2 never advances $34/$38), $40 (sprite ptr),
    // and $66 = 0 (clears Storm/Magneto detached standing-cape flag $66=0x0100 during roll!).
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
    // 1. Keep fighter grounded in controlled Idle action (0x00) with zero native velocity
    //    (avoiding Action 0x22 which spawns Storm's tech-roll wind-swirl every frame!).
    bus.write16(slot_base + kOffControl, 0u);
    bus.write16(slot_base + kOffSubState, 0u);
    bus.write16(slot_base + kOffSubSubState, 0u);
    bus.write8(slot_base + kOffActionState, 0x00u);
    bus.write8(slot_base + kOffActionSubFlag, 0xFFu);
    bus.write8(slot_base + kOffPosture, 2u);
    bus.write8(slot_base + kOffAnimBank, static_cast<u8>(kBankTechRoll));
    bus.write8(slot_base + kOffAnimIdx,
               ps.is_forward != 0u ? static_cast<u8>(kAnimRollForward) : static_cast<u8>(kAnimRollBack));
    bus.write8(slot_base + kOffHitstun, 0u);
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
    const u8 invuln_end = (ps.is_tech_roll != 0u) ? kTechInvulnEnd : kInvulnEnd;
    const u8 cross_end  = (ps.is_tech_roll != 0u) ? kTechCrossThroughEnd : kCrossThroughEnd;
    const bool invuln = (ps.frame >= 1u && ps.frame <= invuln_end);
    bus.write8(slot_base + kOffCanBeHit, invuln ? 0x00u : 0x80u);
    bus.write16(slot_base + kOffInvulnFlag, invuln ? 1u : 0u);
    bus.write8(slot_base + kOffInvulnTimer, invuln ? 2u : 0u);
    if (invuln) {
        bus.write32(slot_base + kOffHurtBox01, 0u);
        bus.write32(slot_base + kOffHurtBox23, 0u);
    } else if (ps.frame == invuln_end + 1u) {
        if (ps.saved_hurt_74 != 0u || ps.saved_hurt_78 != 0u) {
            bus.write32(slot_base + kOffHurtBox01, ps.saved_hurt_74);
            bus.write32(slot_base + kOffHurtBox23, ps.saved_hurt_78);
        }
    }

    const bool cross_through = (ps.frame >= 1u && ps.frame <= cross_end);
    bus.write16(slot_base + kOffPushBox, cross_through ? 0u : 4u);
    bus.write8(slot_base + kOffNoPushTimer, cross_through ? 2u : 0u);

    // 4. Advance horizontal world position with smooth KOF deceleration & safe camera/stage clamping
    i32 raw_step = 0;
    if (ps.is_tech_roll != 0u) {
        const std::size_t step_idx = static_cast<std::size_t>(
            std::clamp<int>(static_cast<int>(ps.frame) - 1, 0, static_cast<int>(kTechTotalFrames) - 1));
        raw_step = kTechRollStepPx[step_idx];
    } else {
        const std::size_t step_idx = static_cast<std::size_t>(
            std::clamp<int>(static_cast<int>(ps.frame) - 1, 0, static_cast<int>(kTotalFrames) - 1));
        raw_step = kRollStepPx[step_idx];
    }
    const i32 step = raw_step * static_cast<i32>(ps.dir_x);
    const i32 cur_x = static_cast<i32>(static_cast<i16>(bus.read16(slot_base + kOffPosX)));
    i32 next_x = cur_x + step;

    // Clamp to max opponent separation so the CPS-2 camera tracks both fighters smoothly,
    // and let Capcom's own camera panning + stage-wall clamping handle screen scrolling!
    if (bus.read8(opp_base + kOffActive) != 0u) {
        const i32 opp_x = static_cast<i32>(static_cast<i16>(bus.read16(opp_base + kOffPosX)));
        next_x = std::clamp(next_x, opp_x - kMaxPlayerSepX, opp_x + kMaxPlayerSepX);
    }

    // Broad CPS-2 stage world safety bounds (same envelope as Mvc2TeamSystem; true stage walls
    // are enforced natively by M68k inside step_frame(), allowing camera scroll behind opponent!).
    next_x = std::clamp(next_x, 0x0028, 0x05D8);

    bus.write16(slot_base + kOffPosX, static_cast<u16>(static_cast<i16>(next_x)));

    // 5. Authentic Capcom animation:
    //    - Ground Tech Roll (Ukemi): goes straight into Bank 0x24 (frames 1..22) -> stands up!
    //    - Standing/Guard Cancel Roll: Stage 1 (frames 1..3) Bank 0x0A crouch -> Stage 2 (frames 4..26) Bank 0x24!
    if (ps.is_tech_roll != 0u) {
        if (ps.roll_seq_addr != 0u && ps.roll_kf_count > 0u) {
            const u32 rel = static_cast<u32>(ps.frame - 1u);
            const u16 kf = static_cast<u16>((rel * static_cast<u32>(ps.roll_kf_count)) /
                                            static_cast<u32>(kTechTotalFrames));
            stamp_anim_keyframe(bus, slot_base, ps.roll_seq_addr,
                                static_cast<u16>(std::min<u16>(kf, static_cast<u16>(ps.roll_kf_count - 1u))));
        }
    } else if (ps.frame <= kCrouchStartupEnd) {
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

        if (ps.vfx_timer > 0u && !super_freeze)    --ps.vfx_timer;
        if (ps.tech_callout > 0u && !super_freeze) --ps.tech_callout;
        if (ps.cooldown > 0u && !super_freeze)     --ps.cooldown;
        if (ps.tech_buffer > 0u && !super_freeze)  --ps.tech_buffer;
        if (ps.tech_late > 0u && !super_freeze)    --ps.tech_late;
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
                const u8 max_frames = (ps.is_tech_roll != 0u) ? kTechTotalFrames : kTotalFrames;
                if (ps.frame > max_frames) {
                    const bool was_tech = (ps.is_tech_roll != 0u);
                    // Roll completed: replicate Capcom's sub_01291E Idle reset cleanly!
                    ps.active = 0u;
                    ps.frame = 0u;
                    ps.is_tech_roll = 0u;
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
                    if (ps.saved_hurt_74 != 0u || ps.saved_hurt_78 != 0u) {
                        bus.write32(slot_base + kOffHurtBox01, ps.saved_hurt_74);
                        bus.write32(slot_base + kOffHurtBox23, ps.saved_hurt_78);
                    }

                    // Load authentic standing Idle animation (Bank 0x00, D1=0x00) so a roll
                    // started from Walking or Knockdown immediately restores Idle + standing hurtboxes!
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
                        // For Tech Roll, set AnimTimer=1 so sub_001AC2 immediately refreshes standing hurtboxes on next tick
                        bus.write16(slot_base + kOffAnimTimer, was_tech ? 1u : (dur > 0u ? dur : 4u));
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
                            u8 facing = bus.read8(slot_base + kOffFacing);
                            if (my_x < opp_x) facing = static_cast<u8>(facing | 0x01u);
                            else              facing = static_cast<u8>(facing & static_cast<u8>(~0x01u));
                            bus.write8(slot_base + kOffFacing, facing);
                        }
                    }
                    continue;
                }
                apply_roll_frame_to_bus(bus, slot_base, opp_base, ps);
            }
            continue;
        }

        // Keep swallowing held LP/MP immediately after roll ends to prevent stray punches
        if (ps.swallow_lp_mp != 0u) {
            inp.lp = false;
            inp.mp = false;
        }

        if (super_freeze || ps.cooldown > 0u) continue;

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

        const u8  posture     = bus.read8(slot_base + kOffPosture);
        const u8  action      = bus.read8(slot_base + kOffActionState);
        const u16 ctrl        = bus.read16(slot_base + kOffControl);
        const u8  hitstun     = bus.read8(slot_base + kOffHitstun);
        const u16 hp_now_val  = bus.read16(slot_base + kOffHealth);
        const i16 pos_y       = static_cast<i16>(bus.read16(slot_base + kOffPosY));
        const i16 floor_y     = static_cast<i16>(bus.read16(slot_base + kOffFloorY));
        const i32 vel_y       = static_cast<i32>(bus.read32(slot_base + kOffVelY));
        const bool alive      = (hp_now_val > 0u);
        const bool grab_lock  = is_grab_victim_control(ctrl);

        const bool facing_right = is_facing_right(bus, slot_base);
        const i8 input_dx = static_cast<i8>((inp.right ? 1 : 0) - (inp.left ? 1 : 0));
        const bool holding_fwd =
            (input_dx != 0) && ((facing_right && input_dx > 0) || (!facing_right && input_dx < 0));
        const bool holding_back =
            (input_dx != 0) && ((facing_right && input_dx < 0) || (!facing_right && input_dx > 0));

        // Detect ALL authentic CPS-2 knockdown floor-contact / bounce / downed states:
        // 1. Posture == 6: flat knockdown / sweep / ground splat (00DB64 / 00E6EC)
        // 2. Action == 0x1E: first floor bounce / tumble after air knockdown or throw (00E628..00E640: Posture=4, Ctrl=0!)
        // 3. Action == 0x2E: getting up off the floor from knockdown (00E762)
        // 4. Falling toward floor within 20px of stage floor $254(A6) (sub_01252A: VelY >= 0, PosY >= floor_y - 20)
        const bool near_floor_fall =
            (posture == 4u) && (ctrl != 0u) && (vel_y >= 0) &&
            (floor_y != 0) && (pos_y >= static_cast<i16>(floor_y - 20));
        const bool in_knockdown_floor =
            (posture == 6u) || (action == 0x1Eu) || (action == 0x2Eu) || near_floor_fall;

        // Buffer LP+MP while flying/falling in the air (up to 24 frames / ~400ms before floor impact)
        if (pair_triggered && posture == 4u && !in_knockdown_floor && alive && !grab_lock && ctrl != 0u) {
            ps.tech_buffer  = kTechBufferFrames;
            ps.tech_dir_fwd = holding_fwd ? 1u : 0u;
            inp.lp = false;
            inp.mp = false;
            ps.swallow_lp_mp = 1u;
            ps.lp_recent = 0u;
            ps.mp_recent = 0u;
            continue;
        }

        // Launch Ground Tech Roll (Ukemi) effortlessly on floor impact, bounce (0x1E), or downed (Posture=6 / 0x2E)
        const bool can_ground_tech = in_knockdown_floor && alive && !grab_lock;

        bool launch = false;
        bool guard_cancel = false;
        bool tech_roll = false;

        if (can_ground_tech && (ps.tech_buffer > 0u || pair_triggered)) {
            launch = true;
            tech_roll = true;
        } else if (pair_triggered && is_grounded_posture(posture)) {
            const bool in_guard = is_guard_action(action);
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
            } else if (ctrl == 0u && hitstun == 0u) {
                // Allow all neutral/movement ground states AND early startup cancel (action 0x28)
                // when LP & MP were pressed 1..5 frames apart on a gamepad!
                const bool recent_stagger =
                    (ps.lp_recent > 0u || ps.mp_recent > 0u) && (lp_now || mp_now);
                if (is_neutral_ground_action(action) || (action == 0x28u && recent_stagger)) {
                    launch = true;
                }
            }
        }

        if (!launch) continue;

        // Swallow LP+MP completely so zero stray punches or accidental dashes leak to M68k!
        inp.lp = false;
        inp.mp = false;
        ps.swallow_lp_mp = 1u;
        ps.lp_recent = 0u;
        ps.mp_recent = 0u;

        // Determine Roll direction:
        // - Ground Tech Roll: Neutral/Back -> Back Roll (safe escape from OTG/Supers); Forward -> Forward Roll
        // - Standing/Guard Cancel Roll: Back -> Back Roll; Neutral/Forward -> Forward Roll
        bool go_forward = false;
        if (tech_roll) {
            go_forward = (ps.tech_buffer > 0u) ? (ps.tech_dir_fwd != 0u) : holding_fwd;
            ps.tech_buffer  = 0u;
            ps.tech_dir_fwd = 0u;
            ps.tech_late    = 0u;
            ps.tech_callout = kTechCalloutFrames;
            if (floor_y != 0) {
                bus.write16(slot_base + kOffPosY, static_cast<u16>(floor_y));
                bus.write16(slot_base + kOffPosYFrac, 0u);
            }
            bus.write8(slot_base + kOffAirFlagAA, 0u);
            bus.write8(slot_base + kOffAirFlag145, 0u);
            bus.write8(slot_base + kOffTechWindow, 0u);
            bus.write8(slot_base + kOffUntechable, 0u);
            bus.write16(slot_base + kOffKnockdownTimer, 0u);
            bus.write8(slot_base + kOffHitstop, 0u);
            bus.write8(slot_base + kOffHitstun, 0u);
        } else {
            go_forward = !holding_back;
        }

        ps.active          = 1u;
        ps.frame           = 1u;
        ps.is_forward      = go_forward ? 1u : 0u;
        ps.dir_x           = go_forward ? (facing_right ? 1 : -1) : (facing_right ? -1 : 1);
        ps.is_guard_cancel = guard_cancel ? 1u : 0u;
        ps.is_tech_roll    = tech_roll ? 1u : 0u;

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

        // Output-only KOF visual flash/trail VFX
        ps.vfx_timer = kVfxFrames;
        ps.vfx_guard = guard_cancel ? 1u : 0u;
        ps.vfx_x     = bus.read16(slot_base + kOffPosX);
        ps.vfx_y     = bus.read16(slot_base + kOffPosY);
        ps.vfx_dir_x = ps.dir_x;

        // Strip directional inputs on launch frame too
        inp.up = false; inp.down = false; inp.left = false; inp.right = false;

        apply_roll_frame_to_bus(bus, slot_base, opp_base, ps);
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

        // Re-assert invulnerability ($74..$7B hurtboxes = 0 per sub_010FB4, $106 > 0) and cross-through after M68k step
        const u8 invuln_end = (ps.is_tech_roll != 0u) ? kTechInvulnEnd : kInvulnEnd;
        const u8 cross_end  = (ps.is_tech_roll != 0u) ? kTechCrossThroughEnd : kCrossThroughEnd;
        const bool invuln = (ps.frame >= 1u && ps.frame <= invuln_end);
        bus.write8(slot_base + kOffCanBeHit, invuln ? 0x00u : 0x80u);
        bus.write16(slot_base + kOffInvulnFlag, invuln ? 1u : 0u);
        bus.write8(slot_base + kOffInvulnTimer, invuln ? 2u : 0u);
        if (invuln) {
            bus.write32(slot_base + kOffHurtBox01, 0u);
            bus.write32(slot_base + kOffHurtBox23, 0u);
        }
        if (ps.frame >= 1u && ps.frame <= cross_end) {
            bus.write16(slot_base + kOffPushBox, 0u);
            bus.write8(slot_base + kOffNoPushTimer, 2u);
        }
        bus.write16(slot_base + kOffAttackBox0, 0u);
        bus.write16(slot_base + kOffAttackBox1, 0u);
    }
}

bool RollSystem::needs_overlay() const noexcept {
    if (mode_ == RollMode::Off) return false;
    return players_[0].vfx_timer > 0u || players_[1].vfx_timer > 0u ||
           players_[0].tech_callout > 0u || players_[1].tech_callout > 0u;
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

        if (ps.vfx_timer > 0u) {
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

            // KOF cyan for normal/tech roll, bright gold-white for Guard Cancel Roll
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

        // Spec 022 stylized XMVSF Arcade callout for Ground Tech Roll ("TECH ROLL!")
        if (ps.tech_callout > 0u) {
            constexpr const char* kTechText = "TECH ROLL!";
            const int age = static_cast<int>(kTechCalloutFrames - ps.tech_callout);
            const u8 alpha = (ps.tech_callout < 8u)
                ? static_cast<u8>((static_cast<u32>(ps.tech_callout) * 255u) / 8u)
                : 255u;
            const int scale = 2;
            const int text_w = measure_xmvsf_arcade_text_w(kTechText, scale);
            const int slide = (age < 4) ? ((4 - age) * 5) : 0;
            const int tx = (p == 0) ? (12 - slide) : (canvas_w - text_w - 12 + slide);
            const int ty = 66;
            draw_xmvsf_speed_bars(out_rgba, canvas_w, canvas_h, tx - 4, ty + 14, text_w + 8, p == 0, alpha, false);
            draw_xmvsf_arcade_text(
                out_rgba, canvas_w, canvas_h, tx, ty, kTechText,
                ArcadeTextPalette::ElectricCyan, scale, age, alpha);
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
