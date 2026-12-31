#include "xmvsf/hal/mvc2_team_system.hpp"
#include "xmvsf/debug/machine_trace.hpp"
#include "xmvsf/hal/arcade_text.hpp"
#include "xmvsf/hal/custom_palette.hpp"
#include "xmvsf/hal/ppu_regs.hpp"
#include "xmvsf/hal/xmvsf_ram_map.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <string>

namespace xmvsf::hal {

namespace {

// ============================================================================
// Verified XMVSF (Euro 961004) CPS-2 Work RAM & ROM Table Addresses (A5 = 0xFF8000)
// ============================================================================
constexpr u32 kAddrRoundState     = 0xFF5000u; // -$3000(A5): 0x08 = active fighting round
constexpr u32 kAddrInGame         = 0xFF5100u; // -$2F00(A5): 0 = Attract/Intro/Title, 1 = active human game (verified 961004)
constexpr u32 kAddrActivePlayers  = 0xFF5101u; // -$2EFF(A5): bit 0 = P1 joined, bit 1 = P2 joined
constexpr u32 kAddrGameMode       = 0xFF5104u; // -$2EFC(A5): 0x04 = CharSelect, 0x08 = Battle
constexpr u32 kAddrSelectSubPhase = 0xFF5144u; // $4(A6): 2 = active select loop
constexpr u32 kAddrSelectLoop     = 0xFF5146u; // $6(A6): 0 = picking teams
constexpr u32 kAddrSelectDoneMask = 0xFF5150u; // $10(A6): bit 0 = P1 finished, bit 1 = P2 finished

constexpr std::array<u32, 2> kAddrCursorBase = {0xFF5180u, 0xFF51A0u}; // P1 / P2 select cursors
// Fighter structs: Point is ALWAYS 0xFF4000 (P1) / 0xFF4400 (P2); Partner/Assist is ALWAYS 0xFF4800 (P1) / 0xFF4C00 (P2)
// Verified in sub_010250 & sub_00FF98 (recomp_part_02.cpp).
constexpr std::array<u32, 2> kAddrPointBase    = {0xFF4000u, 0xFF4400u};
constexpr std::array<u32, 2> kAddrPartnerBase  = {0xFF4800u, 0xFF4C00u};
constexpr std::array<u32, 2> kAddrPartnerCram  = {0x914240u, 0x9142A0u};

// 008: Virtual 3rd Fighter hardware slots & dedicated CRAM OBJ palette blocks (sub_0100E2).
// P1 Partner 2 borrows P2 Partner 1's hardware fighter slot (Pal 21..23, 0x9142A0, $48 = 9),
// P2 Partner 2 borrows P1 Partner 1's hardware fighter slot (Pal 18..20, 0x914240, $48 = 6) —
// 100% free of ALL stage foreground props on all 11 stages (Savage Land waterfall Pal 29 & left
// fern Pal 30, TV Studio cameraman Pal 26, etc.), and cleanly backed up & restored on exit!
constexpr std::array<u32, 2> kAddrExtPartnerBase = {0x00FE0000u, 0x00FE0400u};
constexpr std::array<u32, 2> kAddrExtPartnerCram = {0x009142A0u, 0x00914240u};
constexpr u32 kOffPaletteSlot = 0x0048u; // byte: OBJ palette index ($48)
constexpr u32 kOffPaletteFlag = 0x004Au; // byte: $4A (0xFF = dedicated palette)
constexpr u8 kPaletteSlotP1Partner2 = 9u;
constexpr u8 kPaletteSlotP2Partner2 = 6u;
// Mirror table verified in sub_00FF98: P1=[0xFF50B0, 0xFF50B2], P2=[0xFF50B4, 0xFF50B6]
constexpr u32 kAddrTeamCharMirrorBase = 0xFF50B0u;

// Verified Fighter struct offsets from recomp_out/recomp_part_02.cpp & recomp_part_03.cpp
constexpr u32 kOffActive       = 0x0000u; // byte: 1 = active on-screen, 0 = inactive/benched
constexpr u32 kOffVisible      = 0x0001u; // byte: 1 = sprite visible
constexpr u32 kOffSubState     = 0x0004u; // word: 2 = live combat state
constexpr u32 kOffHurtState    = 0x0006u; // word: 0 = normal, 8 = hitstun/guard, 0xC = knockdown
constexpr u32 kOffHurtSub      = 0x0008u; // long
constexpr u32 kOffPosX         = 0x000Cu; // word (signed integer pixels)
constexpr u32 kOffPosXFrac     = 0x000Eu; // word
constexpr u32 kOffPosY         = 0x0010u; // word (increases downward; y < ground_y = airborne)
constexpr u32 kOffPosYFrac     = 0x0012u; // word
constexpr u32 kOffVelX         = 0x0014u; // long
constexpr u32 kOffAccX         = 0x0018u; // long
constexpr u32 kOffVelY         = 0x001Cu; // long
constexpr u32 kOffAccY         = 0x0020u; // long
constexpr u32 kOffHitbox3C     = 0x003Cu; // word
constexpr u32 kOffSpriteBank   = 0x0047u; // byte: rom[0x08A964 + char_id2 + 1]
constexpr u32 kOffSpriteFlip   = 0x004Bu; // byte: mirrors $A3 facing
constexpr u32 kOffMoveSub      = 0x004Cu; // byte: special sub-variant ($4C)
constexpr u32 kOffMoveStr      = 0x004Du; // byte: special strength ($4D)
constexpr u32 kOffHitstopWord  = 0x004Eu; // word
constexpr u32 kOffCharId2      = 0x0052u; // word: doubled char ID (0x00..0x24)
constexpr u32 kOffHitbox60     = 0x0060u; // word
constexpr u32 kOffHitbox64     = 0x0064u; // word
constexpr u32 kOffHitbox66     = 0x0066u; // word
constexpr u32 kOffHitboxTbl    = 0x0068u; // long: rom32[0x08A9D6 + char_id2 * 2]
constexpr u32 kOffAnimTbl      = 0x006Cu; // long: rom32[0x08A98A + char_id2 * 2]
constexpr u32 kOffHitstopByte  = 0x0085u; // byte
constexpr u32 kOffActionState  = 0x00A0u; // byte: 0x2A = special move / tag-in
constexpr u32 kOffPrevAction   = 0x00A1u; // byte
constexpr u32 kOffFacing       = 0x00A3u; // byte: 1 = facing right, 0 = facing left (verified sub_012604)
constexpr u32 kOffAirState     = 0x00A4u; // byte: 0 = ground, 2 = crouch, 4/6 = airborne
constexpr u32 kOffBodyWidth    = 0x00ABu; // byte: rom16[0x08AFEC + char_id2] & 0xFF
constexpr u32 kOffSideFlag     = 0x00AEu; // byte: 1 = Street Fighter side, 0 = X-Men side
constexpr u32 kOffOppPtr       = 0x00B0u; // long: pointer to opponent Point struct
constexpr u32 kOffWeightProp   = 0x00B9u; // byte: rom16[0x08BC6C + char_id2] & 0xFF
constexpr u32 kOffAnimFrame    = 0x0085u; // byte: ROM animation frame index (sub_010380)
constexpr u32 kOffAnimRequest  = 0x0080u; // byte: requested animation id ($80)
constexpr u32 kOffPendingHit   = 0x0087u; // byte: pending-hit id ($87, nonzero = hit queued)
constexpr u32 kOffPendingHitAttacker = 0x0088u; // long: attacker struct pointer ($88)
constexpr u32 kOffAnimPtr      = 0x008Cu; // long: selected animation frame pointer (sub_010380)
constexpr u32 kOffHitstun      = 0x00D5u; // byte
constexpr u32 kOffSpecialId    = 0x00D6u; // byte: special move ID ($D6)
constexpr u32 kOffHitFlag      = 0x00D7u; // byte
constexpr u32 kOffArmorFlag    = 0x00D9u; // byte: ($250 & 0x84) != 0
constexpr u32 kOffInvuln       = 0x0106u; // byte: invulnerability timer
constexpr u32 kOffFighterHp    = 0x0210u; // word: green HP (0..144)
constexpr u32 kOffSuperLevel   = 0x0214u; // byte: 0..3 Super Stocks (verified sub_016840)
constexpr u32 kOffAltColor     = 0x0217u; // byte: 0 = P1 color, 1 = alt color
constexpr u32 kOffFighterRedHp = 0x021Au; // word: red recoverable HP cap (0..144)
constexpr u32 kOffTeamSlotId   = 0x0220u; // byte: 0 or 1 -> indexes 0xFF50B0/B2 (swapped by sub_010250)
constexpr u32 kOffSlotRole     = 0x0221u; // byte: 0 = Point (FF4000/4400), 1 = Partner (FF4800/4C00)
constexpr u32 kOffPartnerChar  = 0x0222u; // word: partner's doubled char ID
constexpr u32 kOffCramPalPtr   = 0x0228u; // long: CRAM palette base (0x914180/1E0/240/2A0)
constexpr u32 kOffCharMask     = 0x0250u; // long: 1 << ((id == 0x24 ? 0x16 : id) >> 1)
constexpr u32 kOffGroundY      = 0x0254u; // word: stage ground Y coordinate
constexpr u32 kOffSpecialFlag  = 0x0259u; // byte: 6 = VarCounter/Assist special active
constexpr u32 kOffTagCooldown  = 0x025Au; // byte: frames remaining before next manual Tag-In

// Verified ROM Character Metadata & Palette Tables
constexpr u32 kRomTblSpriteBank = 0x0008A964u;
constexpr u32 kRomTblAnimPtr    = 0x0008A98Au;
constexpr u32 kRomTblAnimFrames = 0x0008A918u; // sub_010380: per-character animation frame table
constexpr u32 kRomTblHitboxPtr  = 0x0008A9D6u;
constexpr u32 kRomTblBodyWidth  = 0x0008AFECu;
constexpr u32 kRomTblWeightProp = 0x0008BC6Cu;
constexpr u32 kRomTblPalettes   = 0x001145A8u; // Verified at 009F6A (sub_009F64): 3 palettes (0x60 bytes) per variant

constexpr u16 kMaxHp           = 0x0090u; // 144
/// Happy Birthday horizontal strike window (px): the Assist is only caught by the same hit when it
/// stands on/near the Point the attack was resolved against (assists spawn 48 px behind the Point).
constexpr i32 kHappyBirthdayRange = 80;
constexpr u16 kCharRogue       = 0x0006u;
constexpr u16 kCharApocalypse  = 0x0010u;
constexpr u16 kCharChunLi      = 0x0016u;
constexpr u16 kCharZeroChunLi  = 0x0024u;

// Valid playable roster doubled IDs (excludes 0x10 Apocalypse boss)
constexpr std::array<u16, 17> kPlayableRoster = {
    0x00u, 0x02u, 0x04u, 0x06u, 0x08u, 0x0Au, 0x0Cu, 0x0Eu,
    0x12u, 0x14u, 0x16u, 0x18u, 0x1Au, 0x1Cu, 0x1Eu, 0x20u, 0x22u
};

/// Authentic Capcom per-character signature Assist Attack parameters,
/// extracted directly from XMVSF's Variable Counter jump table at 0x011F66 (sub_011F2A).
struct AssistMoveSpec {
    u8 action_d6;   // $D6(A6): Special move ID
    u8 strength_4d; // $4D(A6): Strength / button variant
    u8 variant_4c;  // $4C(A6): Sub-variant
};

constexpr std::array<AssistMoveSpec, 19> kAssistMoveTable = {{
    {0x04u, 0x00u, 0x00u}, // 0x00 Wolverine   (sub_021BBE: Tornado Claw)
    {0x00u, 0x00u, 0x00u}, // 0x02 Cyclops     (sub_024A2C: Optic Blast)
    {0x08u, 0x00u, 0x00u}, // 0x04 Storm       (sub_026194: Whirlwind)
    {0x06u, 0x04u, 0x00u}, // 0x06 Rogue       (sub_027A40: Rising Punch)
    {0x02u, 0x04u, 0x00u}, // 0x08 Gambit      (sub_02A638: Kinetic Card)
    {0x0Au, 0x00u, 0x00u}, // 0x0A Sabretooth  (sub_02D3C8: Berserker Claw)
    {0x06u, 0x00u, 0x00u}, // 0x0C Juggernaut  (sub_02F950: Juggernaut Punch)
    {0x00u, 0x00u, 0x00u}, // 0x0E Magneto     (sub_0308B6: EM Disruptor)
    {0x0Eu, 0x00u, 0x00u}, // 0x10 Apocalypse  (sub_026166)
    {0x00u, 0x04u, 0x00u}, // 0x12 Ryu         (sub_0336F6: Hadoken)
    {0x02u, 0x04u, 0x00u}, // 0x14 Ken         (sub_035316: Shoryuken)
    {0x00u, 0x04u, 0x00u}, // 0x16 Chun-Li     (sub_0382C6: Kikoken)
    {0x04u, 0x02u, 0x00u}, // 0x18 Dhalsim     (L_039AA8: Yoga Flame — avoids VarCombo hook in $D6=0x02)
    {0x00u, 0x00u, 0x00u}, // 0x1A Zangief     (L_03BEDE: Double Lariat — replaces $D6=0x08 Bear Grab command throw!)
    {0x18u, 0x00u, 0x00u}, // 0x1C M. Bison    (sub_041078: Psycho Shot)
    {0x02u, 0x00u, 0x00u}, // 0x1E Akuma       (sub_0422CC: Gohadoken/Goshoryu)
    {0x02u, 0x04u, 0x00u}, // 0x20 Charlie/Shdw(sub_044F88: Somersault Shell)
    {0x00u, 0x00u, 0x00u}, // 0x22 Cammy       (sub_047684: Spiral Arrow)
    {0x00u, 0x04u, 0x00u}, // 0x24 Zero Chun-Li(sub_0382C6: Kikoken)
}};

[[nodiscard]] AssistMoveSpec assist_move_for(u16 char_id2) noexcept {
    const std::size_t idx = static_cast<std::size_t>(char_id2 >> 1);
    if (idx < kAssistMoveTable.size()) {
        return kAssistMoveTable[idx];
    }
    return AssistMoveSpec{0x00u, 0x00u, 0x00u};
}

/// 008: ROM-verified non-throw Variable Combination Hyper table at 0x011EDE (sub_011EB0).
/// Entries are indexed by doubled char ID ($52 / 2) and hold the hyper's $D6 move ID + $4D strength.
struct TeamHyperMoveSpec {
    u8 action_d6;
    u8 strength_4d;
};

constexpr std::array<TeamHyperMoveSpec, 19> kTeamHyperMoveTable = {{
    {0x08u, 0x00u}, // 0x00 Wolverine   (sub_021C26)
    {0x04u, 0x00u}, // 0x02 Cyclops     (sub_024A88: Mega Optic Blast)
    {0x02u, 0x00u}, // 0x04 Storm       (sub_0261C2)
    {0x30u, 0x00u}, // 0x06 Rogue       (sub_027AC2)
    {0x0Au, 0x04u}, // 0x08 Gambit      (sub_02A694)
    {0x08u, 0x00u}, // 0x0A Sabretooth  (L_02D182: Birdy Heavy Artillery Hyper via sub_059E64)
    {0x02u, 0x04u}, // 0x0C Juggernaut  (sub_02F9B8)
    {0x04u, 0x00u}, // 0x0E Magneto     (sub_03085A)
    {0x0Eu, 0x00u}, // 0x10 Apocalypse  (sub_026166)
    {0x0Au, 0x00u}, // 0x12 Ryu         (sub_03377C: Shinku Hadoken)
    {0x0Cu, 0x00u}, // 0x14 Ken         (sub_0352DC: Shoryureppa)
    {0x06u, 0x04u}, // 0x16 Chun-Li     (sub_038322)
    {0x0Au, 0x04u}, // 0x18 Dhalsim     (sub_03A0F2)
    {0x10u, 0x00u}, // 0x1A Zangief     (sub_03E0DE: Spinning Lariat Hyper)
    {0x0Au, 0x00u}, // 0x1C M. Bison    (sub_04104A)
    {0x1Au, 0x00u}, // 0x1E Akuma       (sub_0422A0: Messatsu Gohado)
    {0x06u, 0x04u}, // 0x20 Charlie/Shdw(sub_044FE4)
    {0x0Eu, 0x04u}, // 0x22 Cammy       (sub_0476E0)
    {0x06u, 0x04u}, // 0x24 Zero Chun-Li(sub_038322)
}};

[[nodiscard]] TeamHyperMoveSpec team_hyper_move_for(u16 char_id2) noexcept {
    const std::size_t idx = static_cast<std::size_t>(char_id2 >> 1);
    if (idx < kTeamHyperMoveTable.size()) {
        return kTeamHyperMoveTable[idx];
    }
    return TeamHyperMoveSpec{0x00u, 0x00u};
}

[[nodiscard]] u16 pick_distinct_fallback_char(u16 c0, u16 c1, int team_idx) noexcept {
    const std::size_t start = (static_cast<std::size_t>(c0 + c1) + static_cast<std::size_t>(team_idx * 5 + 3)) % kPlayableRoster.size();
    for (std::size_t off = 0; off < kPlayableRoster.size(); ++off) {
        const u16 cand = kPlayableRoster[(start + off) % kPlayableRoster.size()];
        if (cand != c0 && cand != c1 && cand != kCharApocalypse) {
            return cand;
        }
    }
    return 0x0012u; // Ryu fallback
}

[[nodiscard]] bool is_same_char_group(u16 a, u16 b) noexcept {
    return a == b;
}

[[nodiscard]] u32 mirror_addr_for(int team_idx, u8 slot_220) noexcept {
    return kAddrTeamCharMirrorBase + static_cast<u32>(team_idx & 1) * 4u + static_cast<u32>(slot_220 & 1u) * 2u;
}

/// Member index (0..2) whose character is `char_id`, or 0xFF when unknown.
/// NOTE: `char_id == 0x00` is WOLVERINE, a valid playable fighter — never reject 0x00!
[[nodiscard]] u8 member_for_char(const Mvc2TeamSystem::TeamState& tm, u16 char_id) noexcept {
    if (char_id > 0x0024u || (char_id & 1u) != 0u) return 0xFFu;
    for (u8 m = 0u; m < 3u; ++m) {
        if (tm.members[m].initialized != 0u && tm.members[m].char_id == char_id) return m;
    }
    return 0xFFu;
}

/// Live fight camera X for a fighter camera layer (`sub_01E800` loads the layer camera struct from
/// the PC table at `0x01E7EC` and reads its X word). CPS-2 sprite mapping is
/// `screen_x = world_x - camera_x - 64`, so the visible window is `[camera_x + 64, camera_x + 448)`.
[[nodiscard]] i32 camera_x_for_layer(const MemoryBus& bus, u8 layer) noexcept {
    if (layer != 0u) {
        const u32 ptr = bus.read32(0x01E7ECu + static_cast<u32>(layer));
        if (ptr >= 0xFF0000u && ptr < 0x01000000u) {
            return static_cast<i32>(static_cast<i16>(bus.read16(ptr)));
        }
    }
    // Fallback to primary stage camera X (0xFF51C0 + 0x0C) rather than 0, which would
    // falsely clamp assist spawns far behind the Point when fighting on the right half of a stage!
    return static_cast<i32>(static_cast<i16>(bus.read16(ram::kStageCameraBase[0] + ram::kOffCamX)));
}

/// Places a summoned fighter `x_offset` px behind its Point without leaving the live viewport.
/// With no room behind (Point at the screen edge) it spawns in front instead.
[[nodiscard]] u16 spawn_x_near_point(
    const MemoryBus& bus,
    u32 point_base,
    i16 point_x,
    i32 dir,
    u32 x_offset) noexcept {
    constexpr i32 kSpriteOriginX = 64;   // CPS-2 OBJ world->screen origin
    constexpr i32 kScreenWidth   = static_cast<i32>(kCps2NativeWidth);
    constexpr i32 kMargin        = 24;
    const i32 cam   = camera_x_for_layer(bus, bus.read8(point_base + 0x0030u));
    // Signed i16 world_x can be negative on the left half of XMVSF stages!
    const i32 min_x = std::max<i32>(cam + kSpriteOriginX + kMargin, -0x0400);
    const i32 max_x = std::min<i32>(cam + kSpriteOriginX + kScreenWidth - kMargin, 0x0600);
    const i32 off   = static_cast<i32>(x_offset);
    const i32 base  = static_cast<i32>(point_x);
    i32 want = base - dir * off;
    if (want < min_x || want > max_x) {
        const i32 alt = base + dir * off;
        want = (alt >= min_x && alt <= max_x) ? alt : std::clamp(want, min_x, max_x);
    }
    return static_cast<u16>(static_cast<i16>(want));
}

/// Seeds the sprite-facing fields of a Team Hyper pose frame taken from the ROM frame tables:
/// `$8C` frame pointer, `$40` sprite list (the emitter draws nothing when it is 0), `$3C` flags,
/// `$62`/`$66` metadata and `$70..$7C` hitbox boxes.
///
/// It deliberately does NOT touch the native animation stepper (`$34`/`$38`/`$3E`/`$85`): writing
/// those for a hardware slot fought Capcom's own stepper and froze/looped the fighter. Held
/// partners only need the frame to *draw* correctly; the Point keeps the native hyper animation.
[[nodiscard]] bool seed_sprite_frame(MemoryBus& bus, u32 slot_base, u16 cid, u32 phase) noexcept {
    const u32 anim_base = bus.read32(kRomTblAnimFrames + static_cast<u32>(cid) * 2u);
    if (anim_base < 0x000080u || anim_base >= 0x3F0000u) return false;
    const u32 hitbox_tbl = bus.read32(kRomTblHitboxPtr + static_cast<u32>(cid) * 2u);
    if (hitbox_tbl >= 0x000080u && hitbox_tbl < 0x3F0000u) {
        bus.write32(slot_base + kOffHitboxTbl, hitbox_tbl);
    }
    const u32 frame_base = anim_base + bus.read16(anim_base + 0x2Au);
    if (frame_base < 0x000080u || frame_base >= 0x3F0000u) return false;
    const u32 frame = frame_base + bus.read16(frame_base + (phase & 7u) * 2u);
    if (frame < 0x000080u || frame >= 0x3F0000u) return false;
    bus.write32(slot_base + kOffAnimPtr, frame);
    bus.write16(slot_base + 0x003Cu, bus.read16(frame + 0u));
    const u32 sprite_list = bus.read32(frame + 4u);
    if (sprite_list >= 0x000080u && sprite_list < 0x3F0000u) {
        bus.write32(slot_base + 0x0040u, sprite_list);
    }
    bus.write32(slot_base + 0x0062u, bus.read32(frame + 8u));
    bus.write16(slot_base + 0x0066u, bus.read16(frame + 12u));
    const u32 hb = bus.read32(slot_base + kOffHitboxTbl);
    const u32 hb_off = static_cast<u32>(bus.read16(frame + 14u)) << 4u;
    if (hb >= 0x000080u && hb < 0x3F0000u && hb + hb_off + 16u <= 0x3F0000u) {
        for (u32 i = 0u; i < 4u; ++i) {
            bus.write32(slot_base + 0x0070u + i * 4u, bus.read32(hb + hb_off + i * 4u));
        }
    }
    return true;
}

// Stamp Capcom's official Jump sprite pose (Bank 0x02, D1 = 0x00) for MvC2-style Team Hyper
// jump-in & leap-out animations on both Hardware Partner 1 and Virtual Partner 2.
void stamp_team_hyper_jump_pose(MemoryBus& bus, u32 slot_base, u16 cid, bool rising) noexcept {
    if (cid > 0x0024u || (cid & 1u) != 0u) return;
    const u32 root = bus.read32(kRomTblAnimFrames + static_cast<u32>(cid) * 2u);
    if (root < 0x00010000u || root >= 0x00380000u) return;
    const i16 bank_off = static_cast<i16>(bus.read16(root + 0x0002u)); // Bank 0x02 = Jump
    const i32 bank_s = static_cast<i32>(root) + static_cast<i32>(bank_off);
    if (bank_s < 0x00010000 || bank_s >= 0x00380000) return;
    const u32 bank = static_cast<u32>(bank_s);
    const u32 seq = bank + static_cast<u32>(bus.read16(bank + 0x0000u));
    if (seq < 0x00010000u || seq + 32u >= 0x00380000u) return;
    // kf[1] = rising/mid-air jump pose, kf[2] = descending/tucked air pose (fallback to kf[0])
    const u32 kf_off = rising ? 16u : 32u;
    const u32 frame = (seq + kf_off + 16u < 0x00380000u && bus.read32(seq + kf_off + 4u) >= 0x00010000u &&
                       bus.read32(seq + kf_off + 4u) < 0x00380000u)
        ? (seq + kf_off) : seq;
    const u32 spr = bus.read32(frame + 4u);
    if (spr < 0x00010000u || spr >= 0x00380000u) return;
    bus.write32(slot_base + kOffAnimPtr, frame);
    bus.write32(slot_base + 0x0038u, frame);
    bus.write16(slot_base + 0x003Eu, 0x0010u);
    bus.write32(slot_base + 0x0040u, spr);
}

[[nodiscard]] PlayerInput& player_input_for(MemoryBus& bus, int team_idx) noexcept {
    return ((team_idx & 1) == 0) ? bus.input().p1 : bus.input().p2;
}

void deactivate_partner_slot(MemoryBus& bus, u32 partner_base, u16 ground_y) noexcept {
    bus.write8(partner_base + kOffActive, 0u);
    bus.write8(partner_base + kOffVisible, 0u);
    bus.write16(partner_base + kOffHitbox60, 0u);
    bus.write16(partner_base + kOffHitbox3C, 0u);
    bus.write16(partner_base + kOffHitbox66, 0u);
    bus.write16(partner_base + kOffHitbox64, 0u);
    bus.write8(partner_base + kOffActionState, 0u);
    bus.write8(partner_base + 0x00A2u, 0xFFu);
    bus.write8(partner_base + kOffSpecialId, 0u);
    bus.write8(partner_base + kOffSpecialFlag, 0u);
    bus.write16(partner_base + kOffHurtState, 0u);
    bus.write32(partner_base + kOffHurtSub, 0u);
    bus.write8(partner_base + kOffHitstun, 0u);
    bus.write32(partner_base + kOffVelX, 0u);
    bus.write32(partner_base + kOffAccX, 0u);
    bus.write32(partner_base + kOffVelY, 0u);
    bus.write32(partner_base + kOffAccY, 0u);
    if (ground_y != 0u) {
        bus.write16(partner_base + kOffPosY, ground_y);
    }
}

// ============================================================================
// Compact 5x7 Pixel Font & Drawing Helpers for 3-Pick Bar & Stacked 3v3 HUD
// ============================================================================
struct Glyph5 {
    char ch;
    std::array<u8, 7> rows;
};

constexpr std::array<Glyph5, 42> kMvcFont = {{
    {' ', {0x00,0x00,0x00,0x00,0x00,0x00,0x00}},
    {'!', {0x04,0x04,0x04,0x04,0x04,0x00,0x04}},
    {':', {0x00,0x04,0x00,0x00,0x00,0x04,0x00}},
    {'.', {0x00,0x00,0x00,0x00,0x00,0x00,0x04}},
    {'-', {0x00,0x00,0x00,0x1F,0x00,0x00,0x00}},
    {'?', {0x0E,0x11,0x01,0x06,0x04,0x00,0x04}},
    {'0', {0x0E,0x11,0x13,0x15,0x19,0x11,0x0E}},
    {'1', {0x04,0x0C,0x04,0x04,0x04,0x04,0x0E}},
    {'2', {0x0E,0x11,0x01,0x06,0x08,0x10,0x1F}},
    {'3', {0x0E,0x11,0x01,0x06,0x01,0x11,0x0E}},
    {'4', {0x02,0x06,0x0A,0x12,0x1F,0x02,0x02}},
    {'5', {0x1F,0x10,0x1E,0x01,0x01,0x11,0x0E}},
    {'6', {0x06,0x08,0x10,0x1E,0x11,0x11,0x0E}},
    {'7', {0x1F,0x01,0x02,0x04,0x08,0x08,0x08}},
    {'8', {0x0E,0x11,0x11,0x0E,0x11,0x11,0x0E}},
    {'9', {0x0E,0x11,0x11,0x0F,0x01,0x02,0x0C}},
    {'A', {0x0E,0x11,0x11,0x1F,0x11,0x11,0x11}},
    {'B', {0x1E,0x11,0x11,0x1E,0x11,0x11,0x1E}},
    {'C', {0x0E,0x11,0x10,0x10,0x10,0x11,0x0E}},
    {'D', {0x1C,0x12,0x11,0x11,0x11,0x12,0x1C}},
    {'E', {0x1F,0x10,0x10,0x1E,0x10,0x10,0x1F}},
    {'F', {0x1F,0x10,0x10,0x1E,0x10,0x10,0x10}},
    {'G', {0x0E,0x11,0x10,0x17,0x11,0x11,0x0E}},
    {'H', {0x11,0x11,0x11,0x1F,0x11,0x11,0x11}},
    {'I', {0x0E,0x04,0x04,0x04,0x04,0x04,0x0E}},
    {'J', {0x07,0x02,0x02,0x02,0x12,0x12,0x0C}},
    {'K', {0x11,0x12,0x14,0x18,0x14,0x12,0x11}},
    {'L', {0x10,0x10,0x10,0x10,0x10,0x10,0x1F}},
    {'M', {0x11,0x1B,0x15,0x15,0x11,0x11,0x11}},
    {'N', {0x11,0x19,0x15,0x13,0x11,0x11,0x11}},
    {'O', {0x0E,0x11,0x11,0x11,0x11,0x11,0x0E}},
    {'P', {0x1E,0x11,0x11,0x1E,0x10,0x10,0x10}},
    {'Q', {0x0E,0x11,0x11,0x11,0x15,0x12,0x0D}},
    {'R', {0x1E,0x11,0x11,0x1E,0x14,0x12,0x11}},
    {'S', {0x0F,0x10,0x10,0x0E,0x01,0x01,0x1E}},
    {'T', {0x1F,0x04,0x04,0x04,0x04,0x04,0x04}},
    {'U', {0x11,0x11,0x11,0x11,0x11,0x11,0x0E}},
    {'V', {0x11,0x11,0x11,0x11,0x11,0x0A,0x04}},
    {'W', {0x11,0x11,0x11,0x15,0x15,0x1B,0x11}},
    {'X', {0x11,0x11,0x0A,0x04,0x0A,0x11,0x11}},
    {'Y', {0x11,0x11,0x0A,0x04,0x04,0x04,0x04}},
    {'Z', {0x1F,0x01,0x02,0x04,0x08,0x10,0x1F}},
}};

const std::array<u8, 7>& glyph5(char raw) noexcept {
    const char ch = static_cast<char>(std::toupper(static_cast<unsigned char>(raw)));
    for (const auto& g : kMvcFont) {
        if (g.ch == ch) return g.rows;
    }
    return kMvcFont[0].rows;
}

void trace_fighter_slot(u64 frame, const MemoryBus& bus, u32 slot) noexcept {
    if (!debug::trace_wants(debug::TraceKind::Fighter)) return;
    debug::FighterSnapshot f{};
    f.slot = slot;
    f.char_id       = bus.read16(slot + kOffCharId2);
    f.active        = bus.read8(slot + kOffActive);
    f.visible       = bus.read8(slot + kOffVisible);
    f.sub_lo        = static_cast<u8>(bus.read16(slot + kOffSubState) & 0xFFu);
    f.sub_hi        = static_cast<u8>(bus.read16(slot + kOffSubState) >> 8u);
    f.action        = bus.read8(slot + kOffActionState);
    f.prev_action   = bus.read8(slot + kOffPrevAction);
    f.special_id    = bus.read8(slot + kOffSpecialId);
    f.special_flag  = bus.read8(slot + kOffSpecialFlag);
    f.invuln        = bus.read8(slot + kOffInvuln);
    f.air           = bus.read8(slot + kOffAirState);
    f.facing        = bus.read8(slot + kOffFacing);
    f.hitstun       = bus.read8(slot + kOffHitstun);
    f.slot_role     = bus.read8(slot + kOffSlotRole);
    f.team_220      = bus.read8(slot + kOffTeamSlotId);
    f.pal48         = bus.read8(slot + kOffPaletteSlot);
    f.pal4a         = bus.read8(slot + kOffPaletteFlag);
    f.pos_x         = static_cast<i16>(bus.read16(slot + kOffPosX));
    f.pos_y         = static_cast<i16>(bus.read16(slot + kOffPosY));
    f.hp            = bus.read16(slot + kOffFighterHp);
    f.red_hp        = bus.read16(slot + kOffFighterRedHp);
    f.phase8        = bus.read16(slot + 0x0008u);
    f.sort44        = bus.read16(slot + 0x0044u);
    f.anim_ptr      = bus.read32(slot + kOffAnimPtr);
    f.hitbox_ptr    = bus.read32(slot + kOffHitboxTbl);
    f.cram_ptr      = bus.read32(slot + kOffCramPalPtr);
    debug::machine_trace().write(debug::make_fighter_record(frame, f));
}

void trace_team_state(u64 frame, int t, const Mvc2TeamSystem::TeamState& tm, u8 mask) noexcept {
    if (!debug::trace_wants(debug::TraceKind::Team)) return;
    debug::TeamSnapshot s{};
    s.team = static_cast<u8>(t);
    s.active        = tm.team_hyper_active;
    s.flash         = tm.team_hyper_flash_timer;
    s.participants  = tm.team_hyper_participants;
    s.p2_active     = tm.team_hyper_p2_active;
    s.hit_count     = tm.team_hyper_hit_count;
    s.prev_chord    = tm.team_hyper_prev_chord;
    s.exit_timer    = tm.team_hyper_exit_timer;
    s.point_index   = tm.point_index;
    s.assist_index  = tm.active_assist_index;
    s.slot0         = tm.slot_member[0];
    s.slot1         = tm.slot_member[1];
    s.roles         = {tm.members[0].role, tm.members[1].role, tm.members[2].role};
    s.hp            = {tm.members[0].green_hp, tm.members[1].green_hp, tm.members[2].green_hp};
    s.char_ids      = {tm.members[0].char_id, tm.members[1].char_id, tm.members[2].char_id};
    s.prev_opp_hp   = tm.team_hyper_prev_opp_hp;
    s.mask          = mask;
    debug::machine_trace().write(debug::make_team_record(frame, s));
}

void trace_fighter_group(u64 frame, const MemoryBus& bus, int t) noexcept {
    trace_fighter_slot(frame, bus, kAddrPointBase[static_cast<std::size_t>(t)]);
    trace_fighter_slot(frame, bus, kAddrPartnerBase[static_cast<std::size_t>(t)]);
    trace_fighter_slot(frame, bus, kAddrExtPartnerBase[static_cast<std::size_t>(t)]);
}

/// Mirrors Capcom's `sub_003BD8` (recomp_part_01.cpp) to cleanly unlink and free any active VFX
/// objects in the `0xFFA080` pool (80 x 0xC0 slots, head `0xFFDF14`, tail `0xFFDF18`, count `0xFFDF1C`,
/// free count `0xFFDF22`, free stack `0xFFDF2C`) whose owner pointer `$54(obj)` matches `owner_base`
/// (e.g. Sabretooth's Birdy Hyper speed-streak trails `type 0x0060` spawned by `sub_059E64` when
/// Sabretooth exits as a Team Hyper Partner / Virtual Partner 2).
void despawn_vfx_owned_by(MemoryBus& bus, u32 owner_base) noexcept {
    constexpr u32 kPoolBase  = 0x00FFA080u;
    constexpr u32 kPoolEnd   = 0x00FFDC80u; // 0x50 * 0xC0 = 0x3C00
    constexpr u32 kAddrHead  = 0x00FFDF14u; // $5F14(A5)
    constexpr u32 kAddrTail  = 0x00FFDF18u; // $5F18(A5)
    constexpr u32 kAddrActN  = 0x00FFDF1Cu; // $5F1C(A5)
    constexpr u32 kAddrFreeN = 0x00FFDF22u; // $5F22(A5)
    constexpr u32 kAddrFreeP = 0x00FFDF2Cu; // $5F2C(A5)

    u16 active_n = bus.read16(kAddrActN);
    if (active_n == 0u || active_n > 0x0050u) return;

    u32 node = bus.read32(kAddrHead);
    for (int guard = 0; guard < 80 && node >= kPoolBase && node < kPoolEnd; ++guard) {
        const u32 next = bus.read32(node + 0x2Cu);
        if (bus.read32(node + 0x54u) == owner_base) {
            // Exact instruction-for-instruction equivalent of sub_003BD8:
            const u32 free_sp = bus.read32(kAddrFreeP) - 4u;
            bus.write32(free_sp, node);
            bus.write32(kAddrFreeP, free_sp);
            bus.write16(kAddrFreeN, static_cast<u16>(bus.read16(kAddrFreeN) + 1u));

            active_n = static_cast<u16>(bus.read16(kAddrActN) - 1u);
            bus.write16(kAddrActN, active_n);

            if (active_n == 0u) {
                bus.write32(kAddrHead, 0u);
                bus.write32(kAddrTail, 0u);
            } else if (bus.read32(kAddrHead) == node) {
                bus.write32(kAddrHead, next);
                if (next >= kPoolBase && next < kPoolEnd) {
                    bus.write32(next + 0x28u, 0u);
                }
            } else if (bus.read32(kAddrTail) == node) {
                const u32 prev = bus.read32(node + 0x28u);
                bus.write32(kAddrTail, prev);
                if (prev >= kPoolBase && prev < kPoolEnd) {
                    bus.write32(prev + 0x2Cu, 0u);
                }
            } else {
                const u32 prev = bus.read32(node + 0x28u);
                if (next >= kPoolBase && next < kPoolEnd) bus.write32(next + 0x28u, prev);
                if (prev >= kPoolBase && prev < kPoolEnd) bus.write32(prev + 0x2Cu, next);
            }
            bus.write8(node + 0x00u, 0u);
            bus.write8(node + 0x01u, 0u);
            bus.write32(node + 0x54u, 0u);
            if (active_n == 0u) break;
        }
        node = next;
    }
}

} // namespace

const char* Mvc2TeamSystem::char_short_name(u16 char_id2, bool is_shadow) noexcept {
    switch (char_id2) {
        case 0x00u: return "WOLV";
        case 0x02u: return "CYC";
        case 0x04u: return "STRM";
        case 0x06u: return "ROGU";
        case 0x08u: return "GAMB";
        case 0x0Au: return "SABR";
        case 0x0Cu: return "JUGG";
        case 0x0Eu: return "MAGN";
        case 0x10u: return "APOC";
        case 0x12u: return "RYU";
        case 0x14u: return "KEN";
        case 0x16u: return "CHUN";
        case 0x18u: return "SIM";
        case 0x1Au: return "GIEF";
        case 0x1Cu: return "BISN";
        case 0x1Eu: return "AKUM";
        case 0x20u: return is_shadow ? "SHDW" : "NASH";
        case 0x22u: return "CAMY";
        case 0x24u: return "ZCHN";
        default:    return "???";
    }
}

void Mvc2TeamSystem::reset() noexcept {
    state_ = Snapshot{};
    pick2_snap_ = {};
    pick3_snap_ = {};
    select_pick3_anim_tick_ = {0u, 0u};
    stage_map_anim_tick_ = {0u, 0u};
}

int Mvc2TeamSystem::living_count(int t) const noexcept {
    const auto& tm = state_.teams[static_cast<std::size_t>(t & 1)];
    int cnt = 0;
    for (const auto& m : tm.members) {
        if (m.role != static_cast<u8>(FighterRoleState::Ko) && m.green_hp > 0u) {
            ++cnt;
        }
    }
    return cnt;
}

u8 Mvc2TeamSystem::active_assist_mask() const noexcept {
    if (mode_ != TeamMode::Mvc2_3v3 || state_.in_battle == 0u) return 0u;
    u8 mask = 0u;
    if (state_.teams[0].active_assist_index < 3u || state_.teams[0].team_hyper_active != 0u) mask |= 1u;
    if (state_.teams[1].active_assist_index < 3u || state_.teams[1].team_hyper_active != 0u) mask |= 2u;
    return mask;
}

u8 Mvc2TeamSystem::active_team_hyper_p2_mask() const noexcept {
    if (mode_ != TeamMode::Mvc2_3v3 || state_.in_battle == 0u) return 0u;
    u8 mask = 0u;
    if (state_.teams[0].team_hyper_p2_active != 0u) mask |= 1u;
    if (state_.teams[1].team_hyper_p2_active != 0u) mask |= 2u;
    return mask;
}

u8 Mvc2TeamSystem::refill_bench_hp(int t) noexcept {
    auto& tm = state_.teams[static_cast<std::size_t>(t & 1)];
    const u8 point_m   = tm.slot_member[0];
    const u8 partner_m = tm.slot_member[1];
    u8 refilled = 0u;
    for (u8 m = 0u; m < 3u; ++m) {
        if (m == point_m || m == partner_m) continue; // Live HW slot: owned by the native structs
        auto& bm = tm.members[m];
        if (bm.role == static_cast<u8>(FighterRoleState::Ko)) continue;
        if (bm.green_hp == kMaxHp && bm.red_hp == kMaxHp) continue;
        bm.green_hp = kMaxHp;
        bm.red_hp   = kMaxHp;
        bm.red_regen_tick = 0u;
        ++refilled;
    }
    return refilled;
}

void mirror_pending_hits_to_assists(MemoryBus& bus, u8 assist_mask) noexcept {
    if (assist_mask == 0u) return;
    for (int t = 0; t < 2; ++t) {
        if ((assist_mask & static_cast<u8>(1u << t)) == 0u) continue;
        const u32 point_base   = kAddrPointBase[static_cast<std::size_t>(t)];
        const u32 partner_base = kAddrPartnerBase[static_cast<std::size_t>(t)];

        // The Assist must be a live, hittable hurtbox (on screen & not in startup/exit invulnerability).
        if (bus.read8(partner_base + kOffActive) == 0u) continue;
        if (bus.read8(partner_base + kOffInvuln) != 0u) continue;
        // Never overwrite a pending hit the Assist already carries (e.g. its own direct hit).
        if (bus.read8(partner_base + kOffPendingHit) != 0u) continue;

        const u8 hit_id = bus.read8(point_base + kOffPendingHit);
        if (hit_id == 0u) continue;
        const u32 attacker = bus.read32(point_base + kOffPendingHitAttacker);
        // The recorded attacker must be a real Work RAM entity (fighter or projectile struct).
        if (attacker < 0xFF0000u || attacker >= 0x01000000u) continue;
        // Same-team registration is never a valid cross-up hit.
        if (attacker == point_base || attacker == partner_base) continue;
        // Both hurtboxes must share the strike: Capcom resolved the hit at the Point's position,
        // so the Assist is only legitimately caught when it stands on the same strike box.
        const i16 point_x   = static_cast<i16>(bus.read16(point_base + kOffPosX));
        const i16 partner_x = static_cast<i16>(bus.read16(partner_base + kOffPosX));
        const i32 dx = static_cast<i32>(partner_x) - static_cast<i32>(point_x);
        if (dx > kHappyBirthdayRange || dx < -kHappyBirthdayRange) continue;

        // Mirror Capcom's registration record so `sub_07C664` resolves this exact attack against
        // both Point and Assist on the same frame (native damage/hitstun/knockback math).
        // `$87` = pending hit id, `$88` = attacker struct pointer, `$80` = requested hit reaction
        // animation (the pass itself propagates `$81` from the attacker's `$80`).
        bus.write8(partner_base + kOffPendingHit, hit_id);
        bus.write32(partner_base + kOffPendingHitAttacker, attacker);
        bus.write8(partner_base + kOffAnimRequest, bus.read8(point_base + kOffAnimRequest));
    }
}

void Mvc2TeamSystem::load_char_cram_palettes(
    MemoryBus& bus,
    u32 cram_dest,
    u16 char_id2,
    u8 alt_color) noexcept {
    if (char_id2 > 0x0024u || (char_id2 & 1u) != 0u) return;
    // Verified at 009F6A (sub_009F64): master table at 0x001145A8 holds ROM ptr per char_id2*2
    const u32 pal_base = bus.read32(kRomTblPalettes + static_cast<u32>(char_id2) * 2u);
    if (pal_base == 0u || pal_base >= 0x3F0000u) return;

    const u32 src_addr = pal_base + (alt_color != 0u ? 0x60u : 0u);
    // Rogue (0x06) loads 1 body palette (16 words = 32 bytes) per 009F86; all others load 3 palettes (48 words)
    const u32 num_words = (char_id2 == kCharRogue) ? 16u : 48u;
    const bool ext_slot = (cram_dest == kAddrExtPartnerCram[0] || cram_dest == kAddrExtPartnerCram[1]);
    for (u32 i = 0u; i < num_words; ++i) {
        const u16 dst_old = bus.read16(cram_dest + i * 2u);
        const u16 src_rgb = bus.read16(src_addr + i * 2u);
        const u16 bright  = ext_slot ? 0xF000u
                          : ((dst_old & 0xF000u) != 0u ? (dst_old & 0xF000u) : 0xF000u);
        bus.write16(cram_dest + i * 2u, static_cast<u16>(bright | (src_rgb & 0x0FFFu)));
    }
}

void Mvc2TeamSystem::load_member_into_partner_slot(
    MemoryBus& bus,
    int team_idx,
    u8 member_idx) noexcept {
    const int t = team_idx & 1;
    auto& tm = state_.teams[static_cast<std::size_t>(t)];
    if (member_idx >= 3u) return;

    const u32 point_base   = kAddrPointBase[static_cast<std::size_t>(t)];
    const u32 partner_base = kAddrPartnerBase[static_cast<std::size_t>(t)];
    auto& mem = tm.members[member_idx];
    const u16 cid = mem.char_id;

    // 1. Update core character ID & ROM table pointers (verified at 01002A..0100DE in sub_00FEB2)
    bus.write16(partner_base + kOffCharId2, cid);
    bus.write8(partner_base + kOffAltColor, mem.alt_color);
    bus.write8(partner_base + kOffSpriteBank, bus.read8(kRomTblSpriteBank + static_cast<u32>(cid) + 1u));
    bus.write32(partner_base + kOffAnimTbl, bus.read32(kRomTblAnimPtr + static_cast<u32>(cid) * 2u));
    bus.write32(partner_base + kOffHitboxTbl, bus.read32(kRomTblHitboxPtr + static_cast<u32>(cid) * 2u));
    bus.write8(partner_base + kOffBodyWidth, static_cast<u8>(bus.read16(kRomTblBodyWidth + cid) & 0xFFu));
    bus.write8(partner_base + kOffWeightProp, static_cast<u8>(bus.read16(kRomTblWeightProp + cid) & 0xFFu));

    const u16 bit_id = (cid == kCharZeroChunLi) ? kCharChunLi : cid;
    const u32 char_mask = 1u << (bit_id >> 1);
    bus.write32(partner_base + kOffCharMask, char_mask);
    bus.write8(partner_base + kOffSideFlag, (char_mask & 0x0007FE00u) != 0u ? 1u : 0u);
    bus.write8(partner_base + kOffArmorFlag, (char_mask & 0x00000084u) != 0u ? 1u : 0u);

    // 2. Clear transient combat/KO state & character-private scratch ($340..$3FF)
    bus.write16(partner_base + kOffSubState, 2u);
    bus.write16(partner_base + kOffHurtState, 0u);
    bus.write32(partner_base + kOffHurtSub, 0u);
    bus.write32(partner_base + kOffVelX, 0u);
    bus.write32(partner_base + kOffAccX, 0u);
    bus.write32(partner_base + kOffVelY, 0u);
    bus.write32(partner_base + kOffAccY, 0u);
    bus.write16(partner_base + kOffHitstopWord, 0u);
    bus.write8(partner_base + kOffHitstopByte, 0u);
    bus.write8(partner_base + kOffActionState, 0u);
    bus.write8(partner_base + kOffHitstun, 0u);
    bus.write8(partner_base + kOffHitFlag, 0u);
    bus.write8(partner_base + kOffSpecialFlag, 0u);
    for (u32 off = 0x0340u; off < 0x0400u; off += 4u) {
        bus.write32(partner_base + off, 0u);
    }

    // 3. Restore member's exact HP/RedHP & keep Capcom's $220 slot polarity intact!
    bus.write16(partner_base + kOffFighterHp, mem.green_hp);
    bus.write16(partner_base + kOffFighterRedHp, mem.red_hp);
    bus.write8(partner_base + kOffSlotRole, 1u);

    const u8 point_220   = static_cast<u8>(bus.read8(point_base + kOffTeamSlotId) & 1u);
    const u8 partner_220 = static_cast<u8>(1u - point_220);
    bus.write8(partner_base + kOffTeamSlotId, partner_220);

    // 4. Sync partner metadata on active Point & Capcom's 0xFF50B0..B6 team mirror table
    //    so sub_010250 + sub_00FF98 automatically load THIS fighter on the next Tag-In / KO-swap,
    //    and clear Capcom's HUD name latch (0xFFFC65 = 0) so sub_006B8E immediately redraws the
    //    authentic Bar 1 & Bar 2 character names from 0xFF4000/4800/4400/4C00+$52!
    bus.write16(point_base + kOffPartnerChar, cid);
    bus.write16(partner_base + kOffPartnerChar, bus.read16(point_base + kOffCharId2));
    bus.write16(mirror_addr_for(t, partner_220), cid);
    bus.write8(0x00FFFC65u, 0u);

    // 5. Upload character's 3 CRAM palettes into Partner's dedicated OBJ palette block
    const u32 cram_ptr = bus.read32(partner_base + kOffCramPalPtr);
    const u32 cram_dest = (cram_ptr >= 0x914000u && cram_ptr < 0x914400u)
        ? cram_ptr : kAddrPartnerCram[static_cast<std::size_t>(t)];
    load_char_cram_palettes(bus, cram_dest, cid, mem.alt_color);

    tm.slot_member[1] = member_idx;
    if (mem.role != static_cast<u8>(FighterRoleState::Ko)) {
        mem.role = static_cast<u8>(FighterRoleState::Inactive);
    }
    mem.initialized = 1u;
    tm.promo_timer = 75u;
}

void Mvc2TeamSystem::spawn_team_hyper_fighter(
    MemoryBus& bus,
    int team_idx,
    u8 member_idx,
    u32 slot_base,
    u16 x_offset,
    u32 cram_dest) noexcept {
    const int t = team_idx & 1;
    auto& tm = state_.teams[static_cast<std::size_t>(t)];
    if (member_idx >= 3u) return;

    const u32 point_base = kAddrPointBase[static_cast<std::size_t>(t)];
    auto& mem = tm.members[member_idx];
    u16 cid = mem.char_id;

    // CRITICAL ORDER: save the outgoing hardware partner BEFORE the $A0..$21F clear below.
    // Clearing first zeroed its $210 HP, so the outgoing member was saved with 0 HP and the
    // next virtual Partner 2 spawned dead (only 2 fighters visible / bugged sprites).
    if (slot_base == kAddrPartnerBase[static_cast<std::size_t>(t)] && tm.slot_member[1] != member_idx) {
        const u8 old_partner = tm.slot_member[1];
        if (old_partner < 3u) {
            auto& old = tm.members[old_partner];
            old.green_hp = bus.read16(slot_base + kOffFighterHp);
            old.red_hp   = bus.read16(slot_base + kOffFighterRedHp);
            old.char_id  = bus.read16(slot_base + kOffCharId2);
            old.alt_color = bus.read8(slot_base + kOffAltColor);
        }
        tm.slot_member[1] = member_idx;
    }

    // A stale member may carry an invalid $52 (uninitialised slot -> garbage sprite pointers).
    // Repair deterministically from the other two members before any ROM table lookup.
    // NOTE: $52 == 0x00 is WOLVERINE, a valid roster entry, so only repair members that were
    // never initialised (or carry an out-of-roster / odd id).
    const bool valid_cid = (cid <= 0x24u && (cid & 1u) == 0u);
    if (!valid_cid || mem.initialized == 0u) {
        const u16 other0 = tm.members[static_cast<std::size_t>((tm.point_index + 1u) % 3u)].char_id;
        const u16 other1 = tm.members[static_cast<std::size_t>((tm.point_index + 2u) % 3u)].char_id;
        cid = pick_distinct_fallback_char(other0, other1, t);
        mem.char_id = cid;
    }

    // Native fighter neutral init (sub_00FEB2, 0x00FF34..0x00FF6E): zero $A0..$21F
    // so no stale action, invuln, hitstun or Super state leaks into the virtual slot,
    // then restore the exact neutral input latches ($82/$83 = 0x80, NOT 0x00!).
    // A zeroed $82/$83 is decoded as a held direction -> fighter walks backwards on its own.
    for (u32 off = 0x00A0u; off <= 0x021Cu; off += 4u) {
        bus.write32(slot_base + off, 0u);
    }
    const u8  side         = static_cast<u8>(t & 1);
    const u8  spawn_facing = bus.read8(point_base + kOffFacing);
    bus.write8(slot_base + 0x0001u, 1u);  // $1: fighter registered for sprite submission
    bus.write8(slot_base + 0x0002u, side); // $2: P1/P2 side (sub_00C196 uses it for facing)
    bus.write8(slot_base + 0x0003u, 1u);  // $3: belongs to a joined player
    bus.write16(slot_base + 0x0044u, side != 0u ? 0x0100u : 0x0080u); // native sprite sort key
    // Copy OBJ priority ($46, indexed into 0x01DFF4 by sub_01DE48/sub_01E004) from Point so
    // virtual Partner 2 renders above stage scroll layers (sc1/sc2/sc3); fallback 0x0C = prio 6.
    const u8 point_prio = bus.read8(point_base + 0x0046u);
    bus.write8(slot_base + 0x0046u, point_prio != 0u ? point_prio : 0x0Cu);
    bus.write8(slot_base + kOffSpriteFlip, spawn_facing);
    bus.write8(slot_base + 0x004Bu, spawn_facing);
    bus.write16(slot_base + 0x004Eu, 0u);
    bus.write16(slot_base + 0x0050u, 0u);
    bus.write8(slot_base + 0x0080u, 0u);  // $80: move selector (0 = neutral)
    bus.write8(slot_base + 0x0082u, 0x80u); // $82: neutral input latch
    bus.write8(slot_base + 0x0083u, 0x80u); // $83: neutral input latch (0 would mean "hold back"!)
    bus.write8(slot_base + 0x0084u, 0u);
    bus.write8(slot_base + 0x0085u, 0u);
    bus.write8(slot_base + 0x0086u, 0u);
    bus.write16(slot_base + 0x00F6u, 0u);
    bus.write16(slot_base + 0x0160u, 0u);
    bus.write8(slot_base + 0x0162u, 0u);
    // Camera layer: sub_01E800 derives the shared OBJ scroll from `$30`/`$32`. A held partner must
    // follow the Point's layer, otherwise it zeroes the scroll for every fighter emitted after it.
    bus.write8(slot_base + 0x0030u, bus.read8(point_base + 0x0030u));
    bus.write16(slot_base + 0x0032u, bus.read16(point_base + 0x0032u));
    bus.write32(slot_base + kOffOppPtr, point_base); // $B0 = own team's Point (sub_00FF98)
    bus.write32(slot_base + 0x0224u, point_base); // $224: partner (Point) pointer for meter sync
    bus.write16(slot_base + 0x0212u, bus.read16(point_base + 0x0212u));
    bus.write16(slot_base + kOffSuperLevel, bus.read16(point_base + kOffSuperLevel));

    // ROM-verified character metadata load (0x01002A..0x0100DE in sub_00FEB2).
    bus.write16(slot_base + kOffCharId2, cid);
    bus.write8(slot_base + kOffAltColor, mem.alt_color);
    bus.write8(slot_base + kOffSpriteBank, bus.read8(kRomTblSpriteBank + static_cast<u32>(cid) + 1u));
    bus.write32(slot_base + kOffAnimTbl, bus.read32(kRomTblAnimPtr + static_cast<u32>(cid) * 2u));
    bus.write32(slot_base + kOffHitboxTbl, bus.read32(kRomTblHitboxPtr + static_cast<u32>(cid) * 2u));
    bus.write8(slot_base + kOffBodyWidth, static_cast<u8>(bus.read16(kRomTblBodyWidth + cid) & 0xFFu));
    bus.write8(slot_base + kOffWeightProp, static_cast<u8>(bus.read16(kRomTblWeightProp + cid) & 0xFFu));

    const u16 bit_id = (cid == kCharZeroChunLi) ? kCharChunLi : cid;
    const u32 char_mask = 1u << (bit_id >> 1);
    bus.write32(slot_base + kOffCharMask, char_mask);
    bus.write8(slot_base + kOffSideFlag, (char_mask & 0x0007FE00u) != 0u ? 1u : 0u);
    bus.write8(slot_base + kOffArmorFlag, (char_mask & 0x00000084u) != 0u ? 1u : 0u);

    // Seed a valid ROM pose frame so the sprite emitter never reads a stale/NULL frame from the
    // previous slot occupant (hardware partner) or from zeroed RAM (virtual 3rd fighter).
    (void)seed_sprite_frame(bus, slot_base, cid, 0u);

    // Clear transient combat/KO state & character-private scratch ($340..$3FF).
    bus.write16(slot_base + kOffSubState, 2u);
    bus.write16(slot_base + kOffHurtState, 0u);
    bus.write32(slot_base + kOffHurtSub, 0u);
    bus.write8(slot_base + kOffHitstun, 0u);
    bus.write8(slot_base + kOffHitFlag, 0u);
    bus.write16(slot_base + kOffHitstopWord, 0u);
    bus.write8(slot_base + kOffHitstopByte, 0u);
    for (u32 off = 0x0340u; off < 0x0400u; off += 4u) {
        bus.write32(slot_base + off, 0u);
    }

    // Restore this member's exact HP/RedHP & keep Capcom's $220 slot polarity intact.
    bus.write16(slot_base + kOffFighterHp, mem.green_hp);
    bus.write16(slot_base + kOffFighterRedHp, mem.red_hp);
    const u8 point_220 = static_cast<u8>(bus.read8(point_base + kOffTeamSlotId) & 1u);
    bus.write8(slot_base + kOffTeamSlotId, static_cast<u8>(1u - point_220));
    bus.write8(slot_base + kOffSlotRole, 1u);
    bus.write16(slot_base + kOffPartnerChar, bus.read16(point_base + kOffCharId2));
    bus.write16(point_base + kOffPartnerChar, cid);
    bus.write32(slot_base + kOffCramPalPtr, cram_dest);
    bus.write32(slot_base + kOffOppPtr, point_base);

    // Staggered MvC2 jump-in spawn: start above & behind the landing point with Jump pose
    // (Bank 0x02), drop cleanly in an 8-frame arc to ground_y, and then unleash the Hyper Combo!
    const i16 point_x = static_cast<i16>(bus.read16(point_base + kOffPosX));
    const u8 facing   = bus.read8(point_base + kOffFacing);
    const i32 dir     = (facing != 0u) ? 1 : -1;
    const u16 target_x = spawn_x_near_point(bus, point_base, point_x, dir, x_offset);
    const i32 start_x  = std::clamp<i32>(
        static_cast<i32>(static_cast<i16>(target_x)) - dir * (static_cast<i32>(kAssistEnterFrames) * 4),
        -0x0400, 0x0600);
    u16 ground_y = bus.read16(point_base + kOffGroundY);
    if (ground_y == 0u) ground_y = bus.read16(point_base + kOffPosY);
    const u16 enter_h = static_cast<u16>(kAssistEnterFrames * 9u);
    const u16 start_y = (ground_y > enter_h) ? static_cast<u16>(ground_y - enter_h) : 0u;
    bus.write16(slot_base + kOffPosX, static_cast<u16>(static_cast<i16>(start_x)));
    bus.write16(slot_base + kOffPosXFrac, 0u);
    bus.write16(slot_base + kOffPosY, start_y);
    bus.write16(slot_base + kOffPosYFrac, 0u);
    bus.write16(slot_base + kOffGroundY, ground_y);
    bus.write32(slot_base + kOffVelX, 0u);
    bus.write32(slot_base + kOffAccX, 0u);
    bus.write32(slot_base + kOffVelY, 0u);
    bus.write32(slot_base + kOffAccY, 0u);
    bus.write8(slot_base + kOffFacing, facing);
    bus.write8(slot_base + kOffSpriteFlip, facing);
    bus.write8(slot_base + kOffAirState, 4u);
    bus.write32(slot_base + kOffOppPtr, kAddrPointBase[static_cast<std::size_t>(1 - t)]);
    bus.write16(slot_base + kOffHurtState, 0u);
    bus.write32(slot_base + kOffHurtSub, 0u);
    bus.write8(slot_base + kOffPrevAction, 0u);
    bus.write8(slot_base + kOffActionState, 0u);
    bus.write8(slot_base + kOffSpecialFlag, 0u);
    bus.write8(slot_base + kOffSpecialId, 0u);
    bus.write8(slot_base + kOffMoveStr, 0u);
    bus.write8(slot_base + kOffMoveSub, 0u);
    bus.write16(slot_base + kOffHitbox60, 0u);
    bus.write16(slot_base + kOffHitbox3C, 0u);
    bus.write16(slot_base + kOffHitbox66, 0u);
    bus.write16(slot_base + kOffHitbox64, 0u);
    stamp_team_hyper_jump_pose(bus, slot_base, cid, false);
    const bool hardware_partner = (slot_base == kAddrPartnerBase[static_cast<std::size_t>(t)]);
    if (hardware_partner) {
        tm.team_hyper_partner_frames = 0u;
    } else {
        bus.write16(slot_base + kOffSubState, 4u); // Pause virtual AI during jump-in; switches to 2 on landing!
        tm.team_hyper_p2_attack_frames = 0u;
    }
    bus.write8(slot_base + kOffInvuln, kTeamHyperInvulnFrames);

    // Set dedicated CRAM OBJ palette offset $48/$4A (verified sub_0100E2 / L_01DFBE)
    // for BOTH Hardware Partner 1 (6/9 -> Pal 18..23) and Virtual Partner 2 (12/15 -> Pal 24..29)
    // so spawned helpers like Sabretooth's Birdy inherit clean per-sprite palettes instead of
    // a stale forced-palette flag ($4A=0, $48|=0x80).
    if (slot_base >= kAddrExtPartnerBase[0]) {
        bus.write8(slot_base + kOffPaletteSlot,
                   (t == 0) ? kPaletteSlotP1Partner2 : kPaletteSlotP2Partner2);
        bus.write8(slot_base + kOffPaletteFlag, 0xFFu);
        // Save the stage's original CRAM words (e.g. TV Studio cameraman in Pal 26) once before
        // Virtual Partner 2 borrows this 3-palette block, so we restore them cleanly on exit.
        if (tm.team_hyper_p2_cram_saved == 0u) {
            for (u32 i = 0u; i < 48u; ++i) {
                tm.ext_cram_backup[i] = bus.read16(cram_dest + i * 2u);
            }
            tm.team_hyper_p2_cram_saved = 1u;
        }
        tm.team_hyper_p2_member = member_idx;
        // Only Sabretooth (0x0A) leaves a long-lived helper (Birdy) on screen after exiting;
        // all other fighters restore the stage's original OBJ palettes immediately on exit so
        // stage props / floor craters / X-Jet tiles never show stale Partner 2 colors!
        tm.team_hyper_p2_cram_frames = (cid == 0x000Au) ? 80u : 1u;
    } else {
        bus.write8(slot_base + kOffPaletteSlot, (t == 0) ? 6u : 9u);
        bus.write8(slot_base + kOffPaletteFlag, 0xFFu);
    }
    load_char_cram_palettes(bus, cram_dest, cid, mem.alt_color);

    bus.write8(slot_base + kOffActive, 1u);
    bus.write8(slot_base + kOffVisible, 1u);
    bus.write8(slot_base + 0x0001u, 1u); // $1: fighter registered for sub_003F4E sprite submission
    mem.role = static_cast<u8>(FighterRoleState::AssistAttack);
    mem.initialized = 1u;
}

void Mvc2TeamSystem::trigger_direct_tag_in(MemoryBus& bus, int team_idx, u8 target_member) noexcept {
    const int t = team_idx & 1;
    auto& tm = state_.teams[static_cast<std::size_t>(t)];
    if (target_member >= 3u || target_member == tm.point_index) return;

    const u32 partner_base = kAddrPartnerBase[static_cast<std::size_t>(t)];

    // Multiplex into the Partner HW slot unless the requested member is already physically there
    // (verify the HW character id, not only the bookkeeping index).
    const u8 resident = member_for_char(tm, bus.read16(partner_base + kOffCharId2));
    if (resident != target_member) {
        if (resident < 3u) {
            tm.members[resident].green_hp = bus.read16(partner_base + kOffFighterHp);
            tm.members[resident].red_hp   = bus.read16(partner_base + kOffFighterRedHp);
        }
        load_member_into_partner_slot(bus, t, target_member);
    }

    // Pulse clean HP+HK (1 frame release + 4 frames press) so Capcom's native sub_013AA8 reliably triggers Tag-In!
    tm.tag_pulse_frames = 5u;
    tm.members[tm.point_index].role = static_cast<u8>(FighterRoleState::TagOut);
    tm.members[target_member].role  = static_cast<u8>(FighterRoleState::TagIn);
}

void Mvc2TeamSystem::begin_assist_call(MemoryBus& bus, int team_idx, u8 target_member) noexcept {
    const int t = team_idx & 1;
    auto& tm = state_.teams[static_cast<std::size_t>(t)];
    if (target_member >= 3u || target_member == tm.point_index) return;

    const u32 point_base   = kAddrPointBase[static_cast<std::size_t>(t)];
    const u32 partner_base = kAddrPartnerBase[static_cast<std::size_t>(t)];
    const u32 opp_base     = kAddrPointBase[static_cast<std::size_t>(1 - t)];

    // Multiplex target reserve into Partner HW slot in 0 frames unless it is already there.
    // Always verify the HW character ($52), not just the bookkeeping index: after a native
    // Tag-In the slot may hold a different fighter than `slot_member[1]` reports.
    const u8 resident = member_for_char(tm, bus.read16(partner_base + kOffCharId2));
    if (resident != target_member) {
        if (resident < 3u) {
            tm.members[resident].green_hp = bus.read16(partner_base + kOffFighterHp);
            tm.members[resident].red_hp   = bus.read16(partner_base + kOffFighterRedHp);
        }
        load_member_into_partner_slot(bus, t, target_member);
    }

    auto& mem = tm.members[target_member];
    const i16 point_x  = static_cast<i16>(bus.read16(point_base + kOffPosX));
    u16 ground_y       = bus.read16(point_base + kOffGroundY);
    if (ground_y == 0u) ground_y = bus.read16(point_base + kOffPosY);
    // Derive reliable facing toward opponent when active so a stale $A3 never spawns the
    // assist far behind or sliding away from the combo target.
    u8 facing = static_cast<u8>(bus.read8(point_base + kOffFacing) & 1u);
    if (bus.read8(opp_base + kOffActive) != 0u) {
        const i16 opp_x = static_cast<i16>(bus.read16(opp_base + kOffPosX));
        if (point_x != opp_x) {
            facing = (point_x < opp_x) ? 1u : 0u;
        }
    }
    const i32 dir      = (facing != 0u) ? 1 : -1;
    const u16 spawn_x  = spawn_x_near_point(bus, point_base, point_x, dir, 48u);
    const u16 spawn_y  = (ground_y > 30u) ? static_cast<u16>(ground_y - 30u) : ground_y;

    bus.write8(partner_base + kOffActive, 1u);
    bus.write8(partner_base + kOffVisible, 1u);
    // Always restore Hardware Partner 1's clean 3-palette offset ($48=6/9, $4A=0xFF) & CRAM
    // so Assist calls (e.g. Magneto EM Disruptor) never inherit a stale Hyper blue afterimage!
    bus.write8(partner_base + kOffPaletteSlot, (t == 0) ? 6u : 9u);
    bus.write8(partner_base + kOffPaletteFlag, 0xFFu);
    load_char_cram_palettes(bus, kAddrPartnerCram[static_cast<std::size_t>(t)], mem.char_id, mem.alt_color);
    bus.write16(partner_base + kOffSubState, 2u);
    bus.write16(partner_base + kOffHurtState, 0u);
    bus.write32(partner_base + kOffHurtSub, 0u);
    bus.write16(partner_base + kOffPosX, static_cast<u16>(static_cast<i16>(spawn_x)));
    bus.write16(partner_base + kOffPosXFrac, 0u);
    bus.write16(partner_base + kOffPosY, spawn_y);
    bus.write16(partner_base + kOffPosYFrac, 0u);
    bus.write32(partner_base + kOffVelX, 0u);
    bus.write32(partner_base + kOffAccX, 0u);
    bus.write32(partner_base + kOffVelY, 0u);
    bus.write32(partner_base + kOffAccY, 0u);
    bus.write8(partner_base + kOffFacing, facing);
    bus.write8(partner_base + kOffSpriteFlip, facing);
    bus.write8(partner_base + kOffActionState, 0u);
    bus.write8(partner_base + kOffAirState, 0u);
    bus.write32(partner_base + kOffOppPtr, opp_base);
    bus.write8(partner_base + kOffInvuln, kAssistEnterFrames);
    bus.write8(partner_base + kOffSlotRole, 1u);
    bus.write16(partner_base + kOffGroundY, ground_y);
    bus.write8(partner_base + kOffSpecialFlag, 0u);
    bus.write16(partner_base + kOffFighterHp, mem.green_hp);
    bus.write16(partner_base + kOffFighterRedHp, mem.red_hp);

    tm.active_assist_index = target_member;
    tm.assist_timer        = 0u;
    tm.assist_prev_hp      = mem.green_hp;
    tm.assist_was_hit      = 0u;
    tm.assist_dir          = facing;
    mem.role               = static_cast<u8>(FighterRoleState::AssistEnter);
}

void Mvc2TeamSystem::check_team_hyper_combo(MemoryBus& bus, int team_idx) noexcept {
    const int t = team_idx & 1;
    auto& tm = state_.teams[static_cast<std::size_t>(t)];
    if (tm.team_hyper_active != 0u || tm.active_assist_index < 3u) {
        tm.team_hyper_prev_chord = 0u;
        return;
    }

    auto& pinp = player_input_for(bus, t);

    // LB + LT chord ONLY (with 4-frame tolerance between digital LB and analog LT trigger).
    // HP + HK belongs to Capcom's native Tag-In swap and must never be stolen!
    if (pinp.assist1) {
        tm.team_hyper_chord_buf[0] = kTeamHyperChordWindow;
    } else if (tm.team_hyper_chord_buf[0] > 0u) {
        --tm.team_hyper_chord_buf[0];
    }
    if (pinp.assist2) {
        tm.team_hyper_chord_buf[1] = kTeamHyperChordWindow;
    } else if (tm.team_hyper_chord_buf[1] > 0u) {
        --tm.team_hyper_chord_buf[1];
    }
    const bool chord = (pinp.assist1 && pinp.assist2) ||
                       (pinp.assist1 && tm.team_hyper_chord_buf[1] > 0u) ||
                       (pinp.assist2 && tm.team_hyper_chord_buf[0] > 0u);
    const bool rising = chord && tm.team_hyper_prev_chord == 0u;
    tm.team_hyper_prev_chord = chord ? 1u : 0u;
    if (!rising) return;

    launch_team_hyper_combo(bus, t, 3u);
}

void Mvc2TeamSystem::launch_team_hyper_combo(MemoryBus& bus, int team_idx, u8 max_participants) noexcept {
    const int t = team_idx & 1;
    auto& tm = state_.teams[static_cast<std::size_t>(t)];
    if (tm.team_hyper_active != 0u || tm.active_assist_index < 3u) return;

    auto& pinp = player_input_for(bus, t);
    const u32 point_base   = kAddrPointBase[static_cast<std::size_t>(t)];
    const u32 partner_base = kAddrPartnerBase[static_cast<std::size_t>(t)];
    const u32 opp_base     = kAddrPointBase[static_cast<std::size_t>(1 - t)];

    const u8 meter = bus.read8(point_base + kOffSuperLevel);
    const bool in_paid_hyper =
        (max_participants >= 3u) &&
        (tm.point_hyper_paid != 0u) &&
        (bus.read8(point_base + kOffActionState) == 0x2Au);
    const u8 min_meter = in_paid_hyper ? 1u : 2u;
    if (meter < min_meter) return;
    const int living = living_count(t);
    if (living < 2) return;

    const bool point_active = (bus.read8(point_base + kOffActive) != 0u);
    const u16 point_hp      = bus.read16(point_base + kOffFighterHp);
    const u8 point_air      = bus.read8(point_base + kOffAirState);
    const u16 point_hurt    = bus.read16(point_base + kOffHurtState);
    // Trust Capcom's authoritative $06(A6) hurt/control word (not $D5 which can stay stale after special hits).
    if (!point_active || point_hp == 0u || point_hurt != 0u ||
        point_air == 4u || point_air == 6u) {
        return;
    }

    // Standard launch: 3 living + 3 stocks -> 3 fighters (cost 3); else 2 stocks -> 2 fighters (cost 2).
    // Mid-Hyper cancel (Option A): Point already paid 1 stock for its active Hyper, so 2 remaining
    // stocks bring in BOTH partners (3 fighters on-screen, cost 2), and 1 stock brings in 1 partner (cost 1).
    u8 participants = 2u;
    u8 meter_cost = 2u;
    if (in_paid_hyper) {
        participants = (living >= 3 && meter >= 2u) ? 3u : 2u;
        meter_cost = static_cast<u8>(participants - 1u);
    } else {
        participants = (max_participants >= 3u && living >= 3 && meter >= 3u) ? 3u : 2u;
        meter_cost = participants;
    }
    auto find_reserve = [&](u8 skip) -> u8 {
        for (u8 k = 0u; k < 3u; ++k) {
            const u8 idx = static_cast<u8>((tm.point_index + 1u + k) % 3u);
            if (idx == skip) continue;
            const auto& m = tm.members[idx];
            if (m.role != static_cast<u8>(FighterRoleState::Ko) && m.green_hp > 0u) return idx;
        }
        return 0xFFu;
    };
    const u8 a1 = find_reserve(0xFFu);
    const u8 a2 = (participants == 3u) ? find_reserve(a1) : 0xFFu;
    if (a1 == 0xFFu || (participants == 3u && a2 == 0xFFu)) return;

    // Deduct every consumed stock up-front. Capcom's native sub_01140C drain is clamped at 0
    // (verified 0x0168B4..0x0168C4), so no double-charge or underflow can occur.
    const u8 new_meter = static_cast<u8>(meter - meter_cost);
    tm.point_hyper_paid = 0u;
    bus.write8(point_base + kOffSuperLevel, new_meter);
    bus.write8(partner_base + kOffSuperLevel, new_meter);

    // Point buffers the native synchronized Super Flash + Hyper move (no swap at the end).
    // Mirror Capcom's sub_011EB0 init ($4=2, $6=0, $8=0, $A4=0, $4C=0): when canceling out of
    // a ground combo (e.g. LP->LK->MP -> LB+LT), stale non-zero $8/$6/$4C caused Wolverine's
    // Berserker Barrage X ($D6=0x08) to skip phase-0 counter init and loop infinitely!
    const TeamHyperMoveSpec point_move = team_hyper_move_for(bus.read16(point_base + kOffCharId2));
    bus.write16(point_base + kOffSubState, 2u);
    bus.write16(point_base + kOffHurtState, 0u);
    bus.write32(point_base + kOffHurtSub, 0u);
    bus.write32(point_base + kOffVelX, 0u);
    bus.write32(point_base + kOffAccX, 0u);
    bus.write32(point_base + kOffVelY, 0u);
    bus.write32(point_base + kOffAccY, 0u);
    bus.write8(point_base + kOffAirState, 0u);
    bus.write8(point_base + kOffPrevAction, bus.read8(point_base + kOffActionState));
    bus.write8(point_base + kOffActionState, 0x2Au);
    // Use normal Point Hyper flag ($259 = 0x00, NOT 0x0C) so Point's ROM Hyper routine calls
    // Capcom's authentic sub_01140C -> 44-frame global Super Freeze ($257=1 -> 0xFF500A=1) +
    // giant Point orange-bar portrait (sub_0669D4, charbar.png) + Super Flash sound!
    bus.write8(point_base + kOffSpecialFlag, 0x00u);
    bus.write8(point_base + kOffSpecialId, point_move.action_d6);
    bus.write8(point_base + kOffMoveStr, point_move.strength_4d);
    bus.write8(point_base + kOffMoveSub, 0u);
    bus.write8(point_base + kOffInvuln, kTeamHyperInvulnFrames);
    tm.team_hyper_point_frames = 0u;

    // Partner 1 enters the hardware partner slot; Partner 2 uses the virtual 3rd-fighter slot.
    spawn_team_hyper_fighter(bus, t, a1, partner_base, 35u,
                             kAddrPartnerCram[static_cast<std::size_t>(t)]);
    if (participants == 3u) {
        spawn_team_hyper_fighter(bus, t, a2,
                                 kAddrExtPartnerBase[static_cast<std::size_t>(t)], 70u,
                                 kAddrExtPartnerCram[static_cast<std::size_t>(t)]);
        tm.team_hyper_p2_active = 1u;
    }

    tm.team_hyper_active          = 1u;
    tm.team_hyper_flash_timer     = kTeamHyperFlashFrames;
    tm.team_hyper_participants    = participants;
    tm.team_hyper_enter_frames    = kAssistEnterFrames; // 8-frame MvC2 jump-in arc before firing Hyper
    tm.team_hyper_leap_out_frames = 0u;
    tm.team_hyper_hit_count       = 0u;
    tm.team_hyper_prev_opp_hp  = bus.read16(opp_base + kOffFighterHp);
    tm.team_hyper_exit_timer   = kTeamHyperExitTimeout;

    // Swallow chord buttons so the trigger frame never produces a 3P/3K macro or a normal.
    pinp.assist1 = false;
    pinp.assist2 = false;
    pinp.hp      = false;
    pinp.hk      = false;
    tm.assist_hold_frames   = {0u, 0u};
    tm.assist_consumed      = {1u, 1u};
    tm.team_hyper_chord_buf = {0u, 0u};
    tm.macro_3p_frames      = 0u;
    tm.macro_3k_frames      = 0u;
}

void Mvc2TeamSystem::handle_battle_inputs_pre(MemoryBus& bus) noexcept {
    for (int t = 0; t < 2; ++t) {
        auto& tm = state_.teams[static_cast<std::size_t>(t)];
        auto& pinp = player_input_for(bus, t);
        const u32 point_base   = kAddrPointBase[static_cast<std::size_t>(t)];
        const u32 partner_base = kAddrPartnerBase[static_cast<std::size_t>(t)];
        const u32 opp_base     = kAddrPointBase[static_cast<std::size_t>(1 - t)];

        // 0. MvC2 Team Hyper Combo (LB+LT or HP+HK) takes priority over Assists/Tag macros!
        check_team_hyper_combo(bus, t);

        // 1. Handle ongoing Direct Tag-In HP+HK synthetic pulse (1f release + 2f clean press)
        //    or LB/LT quick-tap 3P (Forward Dash) / 3K (Super Jump) pulses.
        const bool suppress_chord = (tm.tag_pulse_frames > 0u || tm.macro_3p_frames > 0u || tm.macro_3k_frames > 0u);
        if (tm.tag_pulse_frames > 0u) {
            if (bus.read8(partner_base + kOffActive) != 0u) {
                // Native Tag-In already accepted by Capcom's sub_013AA8 — release synthetic pulse immediately
                tm.tag_pulse_frames = 0u;
            } else if (tm.tag_pulse_frames == 5u) {
                pinp.hp = false;
                pinp.hk = false;
                --tm.tag_pulse_frames;
            } else {
                pinp.lp = false;
                pinp.mp = false;
                pinp.lk = false;
                pinp.mk = false;
                pinp.hp = true;
                pinp.hk = true;
                --tm.tag_pulse_frames;
            }
        } else if (tm.macro_3p_frames > 0u) {
            if (pinp.lk || pinp.mk || pinp.hk || pinp.down) {
                // Cancel remaining 3P macro pulse the instant a kick or crouch (wave-dash) is pressed
                tm.macro_3p_frames = 0u;
            } else {
                pinp.lp = true;
                pinp.mp = true;
                pinp.hp = true;
                --tm.macro_3p_frames;
            }
        } else if (tm.macro_3k_frames > 0u) {
            pinp.lk = true;
            pinp.mk = true;
            pinp.hk = true;
            --tm.macro_3k_frames;
        }

        // 2. Drive Assist pre-frame entrance / special launch / exit motion
        // 2. Active MvC2 Assist State Machine:
        //    Block native HP+HK Tag-In while an Assist or Team Hyper is on screen (MvC2 rule),
        //    so Capcom's sub_013AA8 cannot swap Point/Partner mid-assist and leave a fighter
        //    frozen in partner_base (0xFF4800 / pal 18) on the stage!
        if ((tm.active_assist_index < 3u || tm.team_hyper_active != 0u) && pinp.hp && pinp.hk) {
            pinp.hk = false;
        }
        if (tm.active_assist_index < 3u) {
            auto& amem = tm.members[tm.active_assist_index];
            const auto arole = static_cast<FighterRoleState>(amem.role);
            u16 ground_y = bus.read16(partner_base + kOffGroundY);
            if (ground_y == 0u) ground_y = bus.read16(point_base + kOffGroundY);
            const i32 dir = (tm.assist_dir != 0u) ? 1 : -1;

            if (arole == FighterRoleState::AssistEnter) {
                if (tm.assist_timer >= kAssistEnterFrames) {
                    // Launch authentic Capcom VarCounter signature special move!
                    const AssistMoveSpec spec = assist_move_for(amem.char_id);
                    const u8 facing = bus.read8(point_base + kOffFacing);
                    tm.assist_dir = facing;
                    bus.write8(partner_base + kOffActive, 1u);
                    bus.write8(partner_base + kOffVisible, 1u);
                    bus.write16(partner_base + kOffSubState, 2u);
                    bus.write16(partner_base + kOffHurtState, 0u);
                    bus.write32(partner_base + kOffHurtSub, 0u);
                    if (ground_y != 0u) {
                        bus.write16(partner_base + kOffPosY, ground_y);
                    }
                    bus.write16(partner_base + kOffPosYFrac, 0u);
                    bus.write32(partner_base + kOffVelX, 0u);
                    bus.write32(partner_base + kOffAccX, 0u);
                    bus.write32(partner_base + kOffVelY, 0u);
                    bus.write32(partner_base + kOffAccY, 0u);
                    bus.write8(partner_base + kOffPrevAction, bus.read8(partner_base + kOffActionState));
                    bus.write8(partner_base + kOffActionState, 0x2Au);
                    bus.write8(partner_base + kOffAirState, 0u);
                    bus.write8(partner_base + kOffInvuln, 2u);
                    bus.write8(partner_base + kOffSpecialFlag, 6u);
                    bus.write8(partner_base + kOffSpecialId, spec.action_d6);
                    bus.write8(partner_base + kOffMoveStr, spec.strength_4d);
                    bus.write8(partner_base + kOffMoveSub, spec.variant_4c);
                    bus.write8(partner_base + kOffFacing, facing);
                    bus.write8(partner_base + kOffSpriteFlip, facing);
                    bus.write32(partner_base + kOffOppPtr, opp_base);
                    amem.role = static_cast<u8>(FighterRoleState::AssistAttack);
                    tm.assist_timer = 0u;
                } else {
                    // Drop-in glide toward ground_y
                    const i16 cur_x = static_cast<i16>(bus.read16(partner_base + kOffPosX));
                    const u16 cur_y = bus.read16(partner_base + kOffPosY);
                    const i32 nx = std::clamp<i32>(static_cast<i32>(cur_x) + dir * 3, -0x0400, 0x0600);
                    const u16 ny = (ground_y > cur_y)
                        ? static_cast<u16>(std::min<u32>(ground_y, static_cast<u32>(cur_y) + 5u))
                        : ground_y;
                    bus.write16(partner_base + kOffPosX, static_cast<u16>(static_cast<i16>(nx)));
                    bus.write16(partner_base + kOffPosY, ny);
                    bus.write8(partner_base + kOffInvuln, 2u);
                }
            } else if (arole == FighterRoleState::AssistExit) {
                bus.write16(partner_base + kOffHitbox60, 0u);
                bus.write16(partner_base + kOffHitbox3C, 0u);
                bus.write16(partner_base + kOffHitbox66, 0u);
                bus.write16(partner_base + kOffHitbox64, 0u);
                bus.write8(partner_base + kOffActionState, 0u);
                bus.write8(partner_base + kOffSpecialFlag, 0u);
                // Capcom balance rule: clean exit is invulnerable; interrupted assist loses exit invuln!
                bus.write8(partner_base + kOffInvuln, tm.assist_was_hit == 0u ? 2u : 0u);

                const i16 cur_x = static_cast<i16>(bus.read16(partner_base + kOffPosX));
                const u16 cur_y = bus.read16(partner_base + kOffPosY);
                const i32 nx = std::clamp<i32>(static_cast<i32>(cur_x) - dir * 8, -0x0400, 0x0600);
                const u16 step_up = (tm.assist_timer < kAssistExitFrames)
                    ? static_cast<u16>(kAssistExitFrames - tm.assist_timer)
                    : 4u;
                const u16 ny = (cur_y > step_up) ? static_cast<u16>(cur_y - step_up) : 0u;
                bus.write16(partner_base + kOffPosX, static_cast<u16>(static_cast<i16>(nx)));
                bus.write16(partner_base + kOffPosY, ny);
                bus.write32(partner_base + kOffVelX, 0u);
                bus.write32(partner_base + kOffVelY, 0u);
            }
        }

        // 3. Classify Controls in 3v3 Mode:
        //    - LK + MK (rising edge, !HK)  -> MvC2 Assist 1 (A1) Call
        //    - MK + HK (rising edge, !LK)  -> MvC2 Assist 2 (A2) Call
        //    - Hold LB (>= 36f, ~0.60s)    -> Direct Manual Tag-In to A1
        //    - Hold LT (>= 36f, ~0.60s)    -> Direct Manual Tag-In to A2
        //    - Press LB (Frame 1, 0-lat)   -> 3P Macro (LP+MP+HP: Ground Wave-Dash / Air Dash / Advancing Guard)
        //    - Quick Tap LT (< 36f release)-> 3K Macro (LK+MK+HK: Super Jump)
        const std::array<bool, 2> btn_held = {pinp.assist1, pinp.assist2};
        const bool point_active = (bus.read8(point_base + kOffActive) != 0u);
        const u16 point_hp      = bus.read16(point_base + kOffFighterHp);
        const u8 point_air      = bus.read8(point_base + kOffAirState);
        const u16 point_hurt    = bus.read16(point_base + kOffHurtState);
        const u8 tag_cd         = bus.read8(point_base + kOffTagCooldown);
        const bool partner_busy = (bus.read8(partner_base + kOffActive) != 0u);

        // 3a. LK+MK (A1) & MK+HK (A2) Assist Call Chords (excluding 3K = LK+MK+HK!)
        const bool all_3k = (pinp.lk && pinp.mk && pinp.hk);
        const std::array<bool, 2> chord_now = {
            (!suppress_chord && !all_3k && pinp.lk && pinp.mk),
            (!suppress_chord && !all_3k && pinp.mk && pinp.hk)
        };
        for (int c = 0; c < 2; ++c) {
            const std::size_t ci = static_cast<std::size_t>(c);
            const bool rising = (chord_now[ci] && tm.prev_assist_chord[ci] == 0u);
            tm.prev_assist_chord[ci] = chord_now[ci] ? 1u : 0u;
            if (!rising) continue;

            const u8 target_m = static_cast<u8>((tm.point_index + 1u + static_cast<u8>(c)) % 3u);
            const auto& tmem  = tm.members[target_m];
            const bool target_alive = (tmem.role != static_cast<u8>(FighterRoleState::Ko) && tmem.green_hp > 0u);

            if (tm.active_assist_index == 0xFFu &&
                tm.tag_pulse_frames == 0u &&
                !partner_busy &&
                point_active && point_hp > 0u &&
                target_alive &&
                tmem.assist_cooldown == 0u) {
                begin_assist_call(bus, t, target_m);
                // Swallow the chord buttons for the ENTIRE hold + staggered release so Point
                // never whiffs MK/HK on frame 2 or when lifting one finger slightly before the other!
                tm.assist_chord_swallow[ci] = 1u;
            }
        }
        // Keep swallowing chord buttons until BOTH buttons of that chord are fully released
        if (tm.assist_chord_swallow[0] != 0u) {
            if (pinp.lk || pinp.mk) {
                pinp.lk = false;
                pinp.mk = false;
            } else {
                tm.assist_chord_swallow[0] = 0u;
            }
        }
        if (tm.assist_chord_swallow[1] != 0u) {
            if (pinp.mk || pinp.hk) {
                pinp.mk = false;
                pinp.hk = false;
            } else {
                tm.assist_chord_swallow[1] = 0u;
            }
        }

        // 3b. LB & LT Hold (>= 36f -> Direct Tag-In A1/A2) vs Quick Tap (< 36f -> 3P Dash / 3K Super Jump)
        for (int b = 0; b < 2; ++b) {
            const std::size_t bi = static_cast<std::size_t>(b);
            u8 target_m = static_cast<u8>((tm.point_index + 1u + static_cast<u8>(b)) % 3u);
            auto is_member_alive = [&](u8 m) noexcept -> bool {
                const auto& mem = tm.members[m];
                return mem.role != static_cast<u8>(FighterRoleState::Ko) && mem.green_hp > 0u;
            };
            bool target_alive = is_member_alive(target_m);
            if (!target_alive) {
                // If requested reserve (e.g. A1 on LB) is already KO'd, fall back to the surviving reserve!
                const u8 alt_m = static_cast<u8>((tm.point_index + 1u + static_cast<u8>(1 - b)) % 3u);
                if (is_member_alive(alt_m)) {
                    target_m = alt_m;
                    target_alive = true;
                }
            }

            if (btn_held[bi]) {
                if (tm.assist_hold_frames[bi] < kHoldTagFrames) {
                    ++tm.assist_hold_frames[bi];
                }
                // Fire 3P (LP+MP+HP) INSTANTLY on Frame 1 of LB press (0-frame latency!) for both
                // ground (wave-dash / Advancing Guard) and air (8-way Tri-Dash):
                // - Airborne: 2-frame pulse (this frame + 1) and consume hold (cannot Tag-In in mid-air).
                // - Grounded: crisp 1-frame pulse (macro_3p_frames = 0) so LB -> Down -> LB wave-dashing
                //   has identical 0-latency fluidity to real 3P without polluting crouch frames, while
                //   keeping assist_consumed[0] == 0 so Hold LB (>= 36f) still triggers Direct Tag-In!
                if (b == 0 &&
                    tm.assist_hold_frames[0] == 1u &&
                    tm.assist_consumed[0] == 0u &&
                    tm.tag_pulse_frames == 0u &&
                    !btn_held[1]) {
                    pinp.lp = true;
                    pinp.mp = true;
                    pinp.hp = true;
                    if (point_air == 4u) {
                        tm.macro_3p_frames = 1u;
                        tm.assist_consumed[0] = 1u;
                    }
                }
                // Held >= kHoldTagFrames (~0.60s) -> Direct Manual Tag-In to target_m!
                // Note: check $06(A6) (point_hurt == 0), NOT $D5(A6) which Capcom can leave stale after special hits.
                if (tm.assist_hold_frames[bi] >= kHoldTagFrames &&
                    tm.assist_consumed[bi] == 0u &&
                    tm.active_assist_index == 0xFFu &&
                    tm.tag_pulse_frames == 0u &&
                    !partner_busy &&
                    point_active && point_hp > 0u &&
                    point_air != 4u && point_air != 6u &&
                    point_hurt == 0u &&
                    tag_cd == 0u &&
                    target_alive) {
                    trigger_direct_tag_in(bus, t, target_m);
                    tm.assist_consumed[bi] = 1u;
                }
            } else {
                // Button just released! For LT (b == 1), quick tap (< kHoldTagFrames) -> 3K Super Jump.
                // (LB already fired its 0-latency 3P pulse on Frame 1 of press, so do NOT fire a second 3P on release.)
                if (b == 1 &&
                    tm.assist_hold_frames[bi] > 0u &&
                    tm.assist_hold_frames[bi] < kHoldTagFrames &&
                    tm.assist_consumed[bi] == 0u &&
                    tm.tag_pulse_frames == 0u) {
                    // LT quick tap -> 3K (Super Jump) immediately on this frame + next 2 frames
                    pinp.lk = true;
                    pinp.mk = true;
                    pinp.hk = true;
                    tm.macro_3k_frames = 2u;
                }
                tm.assist_hold_frames[bi] = 0u;
                tm.assist_consumed[bi]    = 0u;
            }
        }
    }
}

void Mvc2TeamSystem::update_assist_fsm_post(MemoryBus& bus, int team_idx) noexcept {
    const int t = team_idx & 1;
    auto& tm = state_.teams[static_cast<std::size_t>(t)];
    if (tm.active_assist_index >= 3u) return;

    const u32 point_base   = kAddrPointBase[static_cast<std::size_t>(t)];
    const u32 partner_base = kAddrPartnerBase[static_cast<std::size_t>(t)];
    auto& amem             = tm.members[tm.active_assist_index];

    u16 ground_y = bus.read16(partner_base + kOffGroundY);
    if (ground_y == 0u) ground_y = bus.read16(point_base + kOffGroundY);

    // 0. Guard against native Point/Partner swap colliding with an active Assist:
    //    if Point now holds the assisting member, clean up partner_base immediately so no
    //    orphaned fighter stays frozen on the stage!
    if (bus.read16(point_base + kOffCharId2) == amem.char_id &&
        bus.read16(partner_base + kOffCharId2) != amem.char_id) {
        deactivate_partner_slot(bus, partner_base, ground_y);
        tm.active_assist_index = 0xFFu;
        tm.assist_timer        = 0u;
        tm.assist_was_hit      = 0u;
        return;
    }

    u16 cur_hp          = bus.read16(partner_base + kOffFighterHp);
    const u16 hurt_st   = bus.read16(partner_base + kOffHurtState);
    const u8 hitstun    = bus.read8(partner_base + kOffHitstun);
    const u8 action     = bus.read8(partner_base + kOffActionState);
    const u16 pos_y     = bus.read16(partner_base + kOffPosY);

    // 1. Check Assist Interruption (CHAR_ASSIST_HIT) & 1.35x Capcom extra assist punish damage!
    if (cur_hp < tm.assist_prev_hp) {
        const u16 delta = static_cast<u16>(tm.assist_prev_hp - cur_hp);
        const u16 extra = static_cast<u16>((static_cast<u32>(delta) * 35u + 50u) / 100u);
        const u16 punished_hp = (cur_hp > extra) ? static_cast<u16>(cur_hp - extra) : 0u;
        bus.write16(partner_base + kOffFighterHp, punished_hp);
        cur_hp = punished_hp;
        tm.assist_was_hit = 1u;
        bus.write8(partner_base + kOffInvuln, 0u);
        if (cur_hp > 0u && amem.role != static_cast<u8>(FighterRoleState::AssistHit)) {
            amem.role = static_cast<u8>(FighterRoleState::AssistHit);
            tm.assist_timer = 0u;
        }
    } else if ((hurt_st == 8u || hurt_st == 0x0Cu || hitstun != 0u) &&
               amem.role != static_cast<u8>(FighterRoleState::AssistExit) &&
               amem.role != static_cast<u8>(FighterRoleState::Ko)) {
        tm.assist_was_hit = 1u;
        bus.write8(partner_base + kOffInvuln, 0u);
        if (amem.role != static_cast<u8>(FighterRoleState::AssistHit)) {
            amem.role = static_cast<u8>(FighterRoleState::AssistHit);
            tm.assist_timer = 0u;
        }
    }

    tm.assist_prev_hp = cur_hp;
    amem.green_hp     = cur_hp;
    amem.red_hp       = bus.read16(partner_base + kOffFighterRedHp);

    // 2. Dead Assist (KO while assisting!)
    if (cur_hp == 0u) {
        amem.role   = static_cast<u8>(FighterRoleState::Ko);
        amem.red_hp = 0u;
        bus.write16(partner_base + kOffFighterRedHp, 0u);
        ++tm.assist_timer;
        if (tm.assist_timer >= 28u || (hurt_st == 0u && hitstun == 0u && pos_y >= ground_y)) {
            deactivate_partner_slot(bus, partner_base, ground_y);
            tm.active_assist_index = 0xFFu;
            tm.assist_timer        = 0u;
            tm.assist_was_hit      = 0u;
        }
        return;
    }

    // 3. Phase transitions: AssistEnter -> AssistAttack -> AssistHit -> AssistExit -> Inactive
    const auto arole = static_cast<FighterRoleState>(amem.role);
    if (arole == FighterRoleState::AssistEnter) {
        ++tm.assist_timer;
    } else if (arole == FighterRoleState::AssistAttack) {
        ++tm.assist_timer;
        const bool move_done = (tm.assist_timer >= 12u && action != 0x2Au);
        const bool timed_out = (tm.assist_timer >= kAssistMaxAttackFrms);
        if ((move_done || timed_out) && hurt_st == 0u && hitstun == 0u) {
            amem.role = static_cast<u8>(FighterRoleState::AssistExit);
            tm.assist_timer = 0u;
        }
    } else if (arole == FighterRoleState::AssistHit) {
        // Stay in AssistHit while juggled/knocked down; once recovered on ground (or after 150f
        // hard safety timeout so an interrupted assist can NEVER freeze on stage) -> AssistExit!
        ++tm.assist_timer;
        if ((hurt_st == 0u && hitstun == 0u && (ground_y == 0u || pos_y >= ground_y)) ||
            tm.assist_timer >= 150u) {
            amem.role = static_cast<u8>(FighterRoleState::AssistExit);
            tm.assist_timer = 0u;
        }
    } else if (arole == FighterRoleState::AssistExit) {
        ++tm.assist_timer;
        if (tm.assist_timer >= kAssistExitFrames || pos_y <= 8u) {
            deactivate_partner_slot(bus, partner_base, ground_y);
            amem.role            = static_cast<u8>(FighterRoleState::Inactive);
            amem.assist_cooldown = (tm.assist_was_hit != 0u) ? kAssistCooldownHit : kAssistCooldownNorm;
            tm.active_assist_index = 0xFFu;
            tm.assist_timer        = 0u;
            tm.assist_was_hit      = 0u;
        }
    } else {
        // Guard against an unexpected role overwrite (e.g. native swap during Assist): exit cleanly.
        amem.role = static_cast<u8>(FighterRoleState::AssistExit);
        tm.assist_timer = 0u;
    }
}

void Mvc2TeamSystem::update_team_hyper_post(MemoryBus& bus, int team_idx) noexcept {
    const int t = team_idx & 1;
    auto& tm = state_.teams[static_cast<std::size_t>(t)];
    if (tm.team_hyper_active == 0u) return;

    const u32 point_base   = kAddrPointBase[static_cast<std::size_t>(t)];
    const u32 partner_base = kAddrPartnerBase[static_cast<std::size_t>(t)];
    const u32 ext_base     = kAddrExtPartnerBase[static_cast<std::size_t>(t)];
    const u32 opp_base     = kAddrPointBase[static_cast<std::size_t>(1 - t)];

    const bool in_super_freeze = (bus.read8(0x00FF500Au) != 0u);
    if (tm.team_hyper_flash_timer > 0u) {
        if (in_super_freeze) {
            // Count down while Capcom's 44-frame Super Freeze is active (clamped at 1 until freeze ends)
            if (tm.team_hyper_flash_timer > 1u) {
                --tm.team_hyper_flash_timer;
            }
        } else if (tm.team_hyper_flash_timer < kTeamHyperFlashFrames) {
            // Super Freeze was active and just ended (0xFF500A returned to 0): clear timer & restore
            // Partner 1's CRAM palette (0x914240/0x9142A0) borrowed by sub_0669D4!
            tm.team_hyper_flash_timer = 0u;
            const u8 p1_idx = tm.slot_member[1];
            if (p1_idx < 3u) {
                const auto& p1m = tm.members[p1_idx];
                load_char_cram_palettes(bus, kAddrPartnerCram[static_cast<std::size_t>(t)],
                                        p1m.char_id, p1m.alt_color);
            }
        } else if (tm.team_hyper_point_frames >= 24u) {
            // Safety fallback: if Point was interrupted before ever entering sub_01140C Super Freeze
            tm.team_hyper_flash_timer = 0u;
        }
    }

    // While Capcom's global Super Freeze (0xFF500A) is active, hold all Team Hyper
    // attack/exit timers frozen so all 3 fighters unleash together the instant the freeze ends!
    if (in_super_freeze) return;

    // Phase 1 (MvC2 Jump-In): Partner 1 & Partner 2 drop in a crisp 8-frame arc from above/behind
    // onto ground_y with their Jump pose, then ignite their Hyper Combos together upon landing!
    if (tm.team_hyper_enter_frames > 0u) {
        --tm.team_hyper_enter_frames;
        const bool landed = (tm.team_hyper_enter_frames == 0u);
        auto step_enter = [&](u32 slot_base, bool is_hw_partner) noexcept {
            if (bus.read8(slot_base + kOffActive) == 0u) return;
            const u16 cid = bus.read16(slot_base + kOffCharId2);
            const u8 facing = bus.read8(slot_base + kOffFacing);
            const i32 dir = (facing != 0u) ? 1 : -1;
            u16 gy = bus.read16(slot_base + kOffGroundY);
            if (gy == 0u) gy = bus.read16(point_base + kOffGroundY);
            const i16 cx = static_cast<i16>(bus.read16(slot_base + kOffPosX));
            const u16 cy = bus.read16(slot_base + kOffPosY);
            const i32 nx = std::clamp<i32>(static_cast<i32>(cx) + dir * 4, -0x0400, 0x0600);
            const u16 ny = landed ? gy
                : ((gy > cy) ? static_cast<u16>(std::min<u32>(gy, static_cast<u32>(cy) + 9u)) : gy);
            bus.write16(slot_base + kOffPosX, static_cast<u16>(static_cast<i16>(nx)));
            bus.write16(slot_base + kOffPosY, ny);
            bus.write32(slot_base + kOffVelX, 0u);
            bus.write32(slot_base + kOffAccX, 0u);
            bus.write32(slot_base + kOffVelY, 0u);
            bus.write32(slot_base + kOffAccY, 0u);
            bus.write8(slot_base + kOffInvuln, kTeamHyperInvulnFrames);
            if (!landed) {
                bus.write8(slot_base + kOffActionState, 0u);
                bus.write8(slot_base + kOffAirState, 4u);
                bus.write16(slot_base + kOffHitbox60, 0u);
                bus.write16(slot_base + kOffHitbox3C, 0u);
                bus.write16(slot_base + kOffHitbox66, 0u);
                bus.write16(slot_base + kOffHitbox64, 0u);
                stamp_team_hyper_jump_pose(bus, slot_base, cid, false);
            } else {
                const TeamHyperMoveSpec spec = team_hyper_move_for(cid);
                bus.write16(slot_base + kOffSubState, 2u);
                bus.write16(slot_base + kOffHurtState, 0u);
                bus.write32(slot_base + kOffHurtSub, 0u);
                bus.write8(slot_base + kOffAirState, 0u);
                bus.write8(slot_base + kOffPrevAction, 0u);
                bus.write8(slot_base + kOffActionState, 0x2Au);
                bus.write8(slot_base + kOffSpecialFlag, (cid == 0x001Au) ? 0x08u : 0x0Cu);
                bus.write8(slot_base + kOffSpecialId, spec.action_d6);
                bus.write8(slot_base + kOffMoveStr, spec.strength_4d);
                bus.write8(slot_base + kOffMoveSub, 0u);
                bus.write32(slot_base + kOffOppPtr, opp_base);
                if (is_hw_partner) tm.team_hyper_partner_frames = 0u;
                else tm.team_hyper_p2_attack_frames = 0u;
            }
        };
        step_enter(partner_base, true);
        if (tm.team_hyper_p2_active != 0u) step_enter(ext_base, false);
        tm.team_hyper_prev_opp_hp = bus.read16(opp_base + kOffFighterHp);
        return;
    }

    // Phase 3 (MvC2 Leap-Out): After their Hyper Combos finish, Partner 1 & Partner 2 leap
    // upward & backward off-screen (matching AssistExit), then cleanly deactivate & restore CRAM!
    if (tm.team_hyper_leap_out_frames > 0u) {
        --tm.team_hyper_leap_out_frames;
        const u16 step_up = static_cast<u16>(std::max<int>(5, static_cast<int>(tm.team_hyper_leap_out_frames) + 1));
        bool any_visible = false;
        auto step_leap_out = [&](u32 slot_base) noexcept {
            if (bus.read8(slot_base + kOffActive) == 0u) return;
            const u16 cid = bus.read16(slot_base + kOffCharId2);
            const u8 facing = bus.read8(slot_base + kOffFacing);
            const i32 dir = (facing != 0u) ? 1 : -1;
            const i16 cx = static_cast<i16>(bus.read16(slot_base + kOffPosX));
            const u16 cy = bus.read16(slot_base + kOffPosY);
            const i32 nx = std::clamp<i32>(static_cast<i32>(cx) - dir * 9, -0x0400, 0x0600);
            const u16 ny = (cy > step_up) ? static_cast<u16>(cy - step_up) : 0u;
            bus.write16(slot_base + kOffPosX, static_cast<u16>(static_cast<i16>(nx)));
            bus.write16(slot_base + kOffPosY, ny);
            bus.write32(slot_base + kOffVelX, 0u);
            bus.write32(slot_base + kOffAccX, 0u);
            bus.write32(slot_base + kOffVelY, 0u);
            bus.write32(slot_base + kOffAccY, 0u);
            bus.write8(slot_base + kOffActionState, 0u);
            bus.write8(slot_base + kOffAirState, 4u);
            bus.write8(slot_base + kOffSpecialFlag, 0u);
            bus.write8(slot_base + kOffInvuln, 0u);
            bus.write8(slot_base + kOffVisible, 1u);
            bus.write16(slot_base + kOffHitbox60, 0u);
            bus.write16(slot_base + kOffHitbox3C, 0u);
            bus.write16(slot_base + kOffHitbox66, 0u);
            bus.write16(slot_base + kOffHitbox64, 0u);
            stamp_team_hyper_jump_pose(bus, slot_base, cid, true);
            if (ny > 8u) any_visible = true;
        };
        step_leap_out(partner_base);
        if (tm.team_hyper_p2_active != 0u) step_leap_out(ext_base);

        if (tm.team_hyper_leap_out_frames == 0u || !any_visible) {
            tm.team_hyper_leap_out_frames = 0u;
            if (bus.read8(partner_base + kOffActive) != 0u) {
                const u16 hp_pr = bus.read16(partner_base + kOffFighterHp);
                u16 gy = bus.read16(partner_base + kOffGroundY);
                if (gy == 0u) gy = bus.read16(point_base + kOffGroundY);
                if (tm.slot_member[1] < 3u) {
                    auto& mem = tm.members[tm.slot_member[1]];
                    mem.green_hp = hp_pr;
                    mem.red_hp   = bus.read16(partner_base + kOffFighterRedHp);
                    mem.role     = (hp_pr > 0u) ? static_cast<u8>(FighterRoleState::Inactive)
                                               : static_cast<u8>(FighterRoleState::Ko);
                }
                deactivate_partner_slot(bus, partner_base, gy);
            }
            if (tm.team_hyper_p2_active != 0u && bus.read8(ext_base + kOffActive) != 0u) {
                for (u8 m = 0u; m < 3u; ++m) {
                    if (m == tm.point_index || m == tm.slot_member[1]) continue;
                    auto& mem = tm.members[m];
                    if (mem.role != static_cast<u8>(FighterRoleState::AssistAttack)) continue;
                    const u16 hp_p2 = bus.read16(ext_base + kOffFighterHp);
                    mem.green_hp = hp_p2;
                    mem.red_hp   = bus.read16(ext_base + kOffFighterRedHp);
                    mem.role     = (hp_p2 > 0u) ? static_cast<u8>(FighterRoleState::Inactive)
                                               : static_cast<u8>(FighterRoleState::Ko);
                    break;
                }
                bus.write8(ext_base + kOffActive, 0u);
                bus.write8(ext_base + kOffVisible, 0u);
                bus.write8(ext_base + 0x0001u, 0u);
                bus.write16(ext_base + kOffHitbox60, 0u);
                bus.write16(ext_base + kOffHitbox3C, 0u);
                bus.write16(ext_base + kOffHitbox66, 0u);
                bus.write16(ext_base + kOffHitbox64, 0u);
                despawn_vfx_owned_by(bus, ext_base);
            }
            despawn_vfx_owned_by(bus, partner_base);
            despawn_vfx_owned_by(bus, ext_base);
            tm.team_hyper_active       = 0u;
            tm.team_hyper_flash_timer  = 0u;
            tm.team_hyper_participants = 0u;
            tm.team_hyper_p2_active    = 0u;
            if (bus.read8(kAddrPointBase[0] + 0x0257u) == 0u &&
                bus.read8(kAddrPointBase[1] + 0x0257u) == 0u) {
                for (u32 addr = 0x914000u; addr < 0x915000u; addr += 2u) {
                    const u16 cur = bus.read16(addr);
                    if ((cur & 0xF000u) != 0xF000u) {
                        bus.write16(addr, static_cast<u16>(0xF000u | (cur & 0x0FFFu)));
                    }
                }
            }
        }
        return;
    }

    // Safety cap for Point: guarantees no combo-cancelled Hyper (e.g. Wolverine Berserker Barrage X
    // or Gambit Royal Flush) can ever loop infinitely if a character's internal phase counter stalls.
    // Restores authentic ROM Standing Idle (Bank 0x00 / D1 = 0x00) without cutting off normal Hypers!
    if (bus.read8(point_base + kOffActionState) == 0x2Au) {
        if (tm.team_hyper_point_frames < 0xFFu) ++tm.team_hyper_point_frames;
        if (tm.team_hyper_point_frames > kTeamHyperPointMaxFrames) {
            bus.write32(point_base + 0x0014u, 0u); // VelX = 0
            bus.write32(point_base + 0x0018u, 0u); // AccX = 0
            bus.write32(point_base + 0x001Cu, 0u); // VelY = 0
            bus.write32(point_base + 0x0020u, 0u); // AccY = 0
            const u16 gy = bus.read16(point_base + kOffGroundY);
            if (gy != 0u) bus.write16(point_base + 0x0010u, gy); // Snap PosY to ground_y
            bus.write8(point_base + 0x00A4u, 0u);  // Posture = Standing
            bus.write8(point_base + kOffActionState, 0u);
            bus.write8(point_base + 0x00A2u, 0xFFu);
            bus.write8(point_base + kOffSpecialFlag, 0u);
            bus.write8(point_base + kOffSpecialId, 0u);
            bus.write8(point_base + 0x0257u, 0u);
            bus.write16(point_base + kOffHurtState, 0u);
            bus.write32(point_base + kOffHurtSub, 0u);
            bus.write16(point_base + kOffSubState, 0u);
            bus.write16(point_base + 0x000Au, 0u);
            bus.write8(point_base + 0x0060u, 0u);
            bus.write8(point_base + 0x0061u, 0u);
            bus.write16(point_base + kOffHitbox60, 0u);
            bus.write16(point_base + kOffHitbox3C, 0u);
            bus.write16(point_base + kOffHitbox66, 0u);
            bus.write16(point_base + kOffHitbox64, 0u);
            bool loaded_idle = false;
            const u16 cid2 = bus.read16(point_base + kOffCharId2);
            const u32 root = (cid2 <= 0x0024u && (cid2 & 1u) == 0u)
                ? bus.read32(0x0008A918u + static_cast<u32>(cid2) * 2u) : 0u;
            if (root >= 0x00010000u && root < 0x00380000u) {
                const i16 bank_off = static_cast<i16>(bus.read16(root + 0x0000u));
                const i32 bank_s = static_cast<i32>(root) + static_cast<i32>(bank_off);
                if (bank_s >= 0x00010000 && bank_s < 0x00380000) {
                    const u32 bank = static_cast<u32>(bank_s);
                    const u32 seq = bank + static_cast<u32>(bus.read16(bank + 0x0000u));
                    if (seq >= 0x00010000u && seq + 32u < 0x00380000u) {
                        const u16 flg = bus.read16(seq + 0u);
                        const u16 dur = static_cast<u16>(bus.read16(seq + 2u) & 0x7FFFu);
                        const u32 spr = bus.read32(seq + 4u);
                        const u16 m1  = bus.read16(seq + 12u);
                        bus.write32(point_base + 0x0034u, seq);
                        bus.write32(point_base + 0x0038u, seq + 16u);
                        bus.write16(point_base + 0x003Cu, flg);
                        bus.write16(point_base + 0x003Eu, dur > 0u ? dur : 4u);
                        bus.write32(point_base + 0x0040u, spr);
                        bus.write16(point_base + 0x0066u, m1);
                        loaded_idle = true;
                    }
                }
            }
            if (!loaded_idle) bus.write16(point_base + 0x003Eu, 1u);
            tm.team_hyper_point_frames = 0u;
        }
    } else {
        tm.team_hyper_point_frames = 0u;
    }

    // Safety net for the attacking hardware partner: if Capcom's action state ever stops advancing
    // while $A0 is still 0x2A (the old Berserker Barrage re-fire freeze), cap it and strip the move
    // so the hitbox can never fire forever. Clearing $D6/$259 also stops any lingering attack.
    if (bus.read8(partner_base + kOffActive) != 0u) {
        // Keep Hardware Partner 1 on its own CRAM palette block (0x914240 / 0x9142A0 -> $48 = 6/9)
        // so Capcom's Hyper afterimage (+6) never collides with Virtual Partner 2 (0x914300 -> $48 = 12/15).
        bus.write8(partner_base + kOffPaletteSlot, (t == 0) ? 6u : 9u);
        bus.write8(partner_base + kOffPaletteFlag, 0xFFu);
        if (bus.read8(partner_base + kOffActionState) == 0x2Au) {
            if (tm.team_hyper_partner_frames < 0xFFu) ++tm.team_hyper_partner_frames;
            if (tm.team_hyper_partner_frames > kTeamHyperPartnerAttackFrames) {
                bus.write8(partner_base + kOffActionState, 0u);
                bus.write8(partner_base + 0x00A2u, 0xFFu);
                bus.write8(partner_base + kOffSpecialFlag, 0u);
                bus.write8(partner_base + kOffSpecialId, 0u);
                bus.write16(partner_base + kOffHurtState, 0u);
                bus.write32(partner_base + kOffHurtSub, 0u);
                bus.write16(partner_base + kOffHitbox60, 0u);
                bus.write16(partner_base + kOffHitbox3C, 0u);
                bus.write16(partner_base + kOffHitbox66, 0u);
                bus.write16(partner_base + kOffHitbox64, 0u);
            }
        } else {
            tm.team_hyper_partner_frames = 0u;
            // Freeze finished Hardware Partner 1 cleanly ($4=4, invuln=0, visible=1) so Capcom's
            // invuln timer ($0106) never blinks/flickers the fighter while waiting to leap out!
            bus.write16(partner_base + kOffSubState, 4u);
            bus.write8(partner_base + kOffInvuln, 0u);
            bus.write8(partner_base + kOffVisible, 1u);
            if (bus.read8(partner_base + kOffSpecialId) != 0u) {
                bus.write8(partner_base + kOffSpecialId, 0u);
            }
            if (bus.read8(partner_base + kOffSpecialFlag) != 0u) {
                bus.write8(partner_base + kOffSpecialFlag, 0u);
            }
        }
    }

    // Virtual Partner 2 runs its own native ROM Hyper Combo while $A0==0x2A and $4==2
    // (L_00C1C4 live combat, capped at kTeamHyperPartnerAttackFrames = 80f to prevent freezes).
    // Once its Hyper finishes or hits the cap, freeze to $4=4 (L_00E46A bare RTS) with neutral
    // latches so it never enters normal control or walks backwards.
    if (tm.team_hyper_p2_active != 0u && bus.read8(ext_base + kOffActive) != 0u) {
        bus.write8(ext_base + kOffInvuln, kTeamHyperInvulnFrames);
        bus.write8(ext_base + 0x0082u, 0x80u);
        bus.write8(ext_base + 0x0083u, 0x80u);
        const bool p2_attacking = (bus.read8(ext_base + kOffActionState) == 0x2Au &&
                                   bus.read16(ext_base + kOffSubState) == 2u);
        if (p2_attacking) {
            if (tm.team_hyper_p2_attack_frames < 0xFFu) ++tm.team_hyper_p2_attack_frames;
            if (tm.team_hyper_p2_attack_frames > kTeamHyperPartnerAttackFrames) {
                bus.write16(ext_base + kOffSubState, 4u);
                bus.write8(ext_base + kOffActionState, 0u);
                bus.write8(ext_base + kOffSpecialFlag, 0u);
                bus.write8(ext_base + kOffSpecialId, 0u);
                bus.write16(ext_base + kOffHitbox60, 0u);
                bus.write16(ext_base + kOffHitbox3C, 0u);
                bus.write16(ext_base + kOffHitbox66, 0u);
                bus.write16(ext_base + kOffHitbox64, 0u);
            }
        } else {
            bus.write16(ext_base + kOffSubState, 4u);
            bus.write8(ext_base + kOffInvuln, 0u);
            bus.write8(ext_base + kOffVisible, 1u);
            if (bus.read8(ext_base + kOffSpecialId) != 0u) {
                bus.write8(ext_base + kOffSpecialId, 0u);
            }
            if (bus.read8(ext_base + kOffSpecialFlag) != 0u) {
                bus.write8(ext_base + kOffSpecialFlag, 0u);
            }
            const u16 cid = bus.read16(ext_base + kOffCharId2);
            const u32 phase = (static_cast<u32>(kTeamHyperExitTimeout - tm.team_hyper_exit_timer) >> 2u) & 7u;
            if (bus.read32(ext_base + 0x0040u) == 0u) {
                (void)seed_sprite_frame(bus, ext_base, cid, phase);
            }
        }
    }

    // 0.60x MvC2 Team Hyper damage scaling (~4 of 9 gray HP ruler segments = ~64 HP on a full
    // point-blank Triple; 40% floor refund so 1..2 HP multi-hit ticks NEVER round to 0 damage!).
    const u16 opp_hp_now = bus.read16(opp_base + kOffFighterHp);
    if (opp_hp_now < tm.team_hyper_prev_opp_hp) {
        const u16 delta  = static_cast<u16>(tm.team_hyper_prev_opp_hp - opp_hp_now);
        const u16 refund = static_cast<u16>((static_cast<u32>(delta) * 40u) / 100u);
        bus.write16(opp_base + kOffFighterHp, static_cast<u16>(opp_hp_now + refund));
        if (debug::trace_wants(debug::TraceKind::Damage)) {
            std::array<u64, 8> v{};
            v[0] = static_cast<u64>(t);
            v[1] = opp_base;
            v[2] = delta;
            v[3] = refund;
            v[4] = bus.read16(opp_base + kOffFighterHp);
            v[5] = bus.read8(opp_base + kOffHitstun);
            v[6] = tm.team_hyper_hit_count + 1u;
            debug::machine_trace().write(debug::make_record(debug::TraceKind::Damage,
                                                            debug::machine_trace().last_frame(), v));
        }
        ++tm.team_hyper_hit_count;
        if (tm.team_hyper_hit_count >= 8u) {
            const u16 decay = static_cast<u16>((tm.team_hyper_hit_count - 8u) * 2u);
            const u8 hitstun = (decay >= 14u) ? 4u : static_cast<u8>(18u - decay);
            // Only shorten an ACTIVE hitstun timer when opponent is actually in hit/reeling state!
            // Writing $D5 on block chip damage or neutral state left $D5 stuck non-zero permanently,
            // which blocked AirDashSystem / RollSystem for the rest of the round!
            const u8 cur_hitstun = bus.read8(opp_base + kOffHitstun);
            const u16 opp_hurt   = bus.read16(opp_base + kOffHurtState);
            if (opp_hurt != 0u && cur_hitstun > hitstun) {
                bus.write8(opp_base + kOffHitstun, hitstun);
            }
        }
    }
    tm.team_hyper_prev_opp_hp = bus.read16(opp_base + kOffFighterHp);

    if (tm.team_hyper_exit_timer > 0u) --tm.team_hyper_exit_timer;

    // Once the Hyper Attack lifetime finishes — OR both assisting partners have already finished
    // their Supers — transition Partner 1 & Partner 2 into the MvC2 leap-out animation (Phase 3)
    // immediately so finished partners never linger/blink on stage!
    const bool p1_still_attacking =
        (bus.read8(partner_base + kOffActive) != 0u) &&
        (bus.read8(partner_base + kOffActionState) == 0x2Au) &&
        (bus.read16(partner_base + kOffSubState) == 2u);
    const bool p2_still_attacking =
        (tm.team_hyper_p2_active != 0u) &&
        (bus.read8(ext_base + kOffActive) != 0u) &&
        (bus.read8(ext_base + kOffActionState) == 0x2Au) &&
        (bus.read16(ext_base + kOffSubState) == 2u);
    const bool all_partners_finished =
        (!p1_still_attacking && !p2_still_attacking &&
         tm.team_hyper_exit_timer <= static_cast<u8>(kTeamHyperExitTimeout - 20u));
    const u8 hyper_lifetime_elapsed = static_cast<u8>(kTeamHyperExitTimeout - kTeamHyperVirtualExitFrames);
    if (tm.team_hyper_exit_timer <= hyper_lifetime_elapsed || all_partners_finished) {
        const bool any_active = (bus.read8(partner_base + kOffActive) != 0u) ||
                                (tm.team_hyper_p2_active != 0u && bus.read8(ext_base + kOffActive) != 0u);
        if (any_active) {
            tm.team_hyper_leap_out_frames = kAssistExitFrames; // 14-frame leap upward & backward off-screen
            auto prep_leap = [&](u32 slot_base) noexcept {
                if (bus.read8(slot_base + kOffActive) == 0u) return;
                const u16 cid = bus.read16(slot_base + kOffCharId2);
                bus.write16(slot_base + kOffSubState, 4u);
                bus.write8(slot_base + kOffActionState, 0u);
                bus.write8(slot_base + kOffAirState, 4u);
                bus.write8(slot_base + kOffSpecialFlag, 0u);
                bus.write8(slot_base + kOffSpecialId, 0u);
                bus.write8(slot_base + kOffInvuln, 0u);
                bus.write8(slot_base + kOffVisible, 1u);
                bus.write16(slot_base + kOffHitbox60, 0u);
                bus.write16(slot_base + kOffHitbox3C, 0u);
                bus.write16(slot_base + kOffHitbox66, 0u);
                bus.write16(slot_base + kOffHitbox64, 0u);
                stamp_team_hyper_jump_pose(bus, slot_base, cid, true);
            };
            prep_leap(partner_base);
            if (tm.team_hyper_p2_active != 0u) prep_leap(ext_base);
            despawn_vfx_owned_by(bus, partner_base);
            despawn_vfx_owned_by(bus, ext_base);
            return;
        }
        tm.team_hyper_active          = 0u;
        tm.team_hyper_flash_timer     = 0u;
        tm.team_hyper_participants    = 0u;
        tm.team_hyper_p2_active       = 0u;
        tm.team_hyper_enter_frames    = 0u;
        tm.team_hyper_leap_out_frames = 0u;
    }
}

void Mvc2TeamSystem::handle_char_select_pre(MemoryBus& bus) noexcept {
    const u8 active_players = bus.read8(kAddrActivePlayers);
    const u8 done_mask      = bus.read8(kAddrSelectDoneMask);

    for (int p = 0; p < 2; ++p) {
        auto& tm = state_.teams[static_cast<std::size_t>(p)];
        if (tm.dup_warn_timer > 0u) --tm.dup_warn_timer;

        const u8 pbit = static_cast<u8>(1u << p);
        const bool joined = (active_players & pbit) != 0u;
        if (!joined) {
            tm.pick3_stage = 0u;
            tm.prev_picking_first = 0u;
            continue;
        }

        const u32 cur_base     = kAddrCursorBase[static_cast<std::size_t>(p)];
        const u8  locked_count = bus.read8(cur_base + 0x03u);
        const u16 state_word   = bus.read16(cur_base + 0x04u);

        // Fresh Character Select entry -> reset 3-pick state machine
        const bool picking_first = (locked_count == 0u && state_word == 0u);
        if (picking_first && tm.prev_picking_first == 0u) {
            tm.pick3_stage = 0u;
            tm.dup_warn_timer = 0u;
            for (auto& m : tm.members) {
                m = TeamMember{};
            }
            pick2_snap_[static_cast<std::size_t>(p)] = SelectStandingSnap{};
            pick3_snap_[static_cast<std::size_t>(p)] = SelectStandingSnap{};
        }
        tm.prev_picking_first = picking_first ? 1u : 0u;

        // If Pick #2 confirm flash just finished (state_word >= 8 or done bit set) while stage == 1:
        // intercept BEFORE Speed Select / VS Transition to open Pick #3!
        if (tm.pick3_stage == 1u && (state_word >= 8u || (done_mask & pbit) != 0u)) {
            bus.write8(kAddrSelectDoneMask, static_cast<u8>(done_mask & ~pbit));
            bus.write8(cur_base + 0x03u, 1u);  // locked_count = 1
            bus.write16(cur_base + 0x04u, 4u); // state_word = 4 (active picking!)

            // Place cursor on a clean non-duplicate starting character for Pick #3
            const u16 start3 = pick_distinct_fallback_char(tm.members[0].char_id, tm.members[1].char_id, p);
            bus.write16(kAddrPartnerBase[static_cast<std::size_t>(p)] + kOffCharId2, start3);
            bus.write16(mirror_addr_for(p, 1u), start3);
            bus.write16(cur_base + 0x0Cu, start3);

            tm.pick3_stage = 2u;
        }
    }
}

void Mvc2TeamSystem::handle_char_select_post(MemoryBus& bus) noexcept {
    const u8 active_players = bus.read8(kAddrActivePlayers);
    const u8 done_mask      = bus.read8(kAddrSelectDoneMask);

    for (int p = 0; p < 2; ++p) {
        const u8 pbit = static_cast<u8>(1u << p);
        if ((active_players & pbit) == 0u) continue;

        auto& tm = state_.teams[static_cast<std::size_t>(p)];
        const u32 cur_base     = kAddrCursorBase[static_cast<std::size_t>(p)];
        const u16 state_word   = bus.read16(cur_base + 0x04u);
        const u32 point_base   = kAddrPointBase[static_cast<std::size_t>(p)];
        const u32 partner_base = kAddrPartnerBase[static_cast<std::size_t>(p)];

        if (tm.pick3_stage == 0u && state_word == 6u) {
            // Player just confirmed Pick #2 -> capture Member #0 (Point) and Member #1 (Assist 1)!
            tm.members[0].char_id     = bus.read16(point_base + kOffCharId2);
            tm.members[0].alt_color   = bus.read8(point_base + kOffAltColor);
            tm.members[0].green_hp    = kMaxHp;
            tm.members[0].red_hp      = kMaxHp;
            tm.members[0].initialized = 1u;

            tm.members[1].char_id     = bus.read16(partner_base + kOffCharId2);
            tm.members[1].alt_color   = bus.read8(partner_base + kOffAltColor);
            tm.members[1].green_hp    = kMaxHp;
            tm.members[1].red_hp      = kMaxHp;
            tm.members[1].initialized = 1u;

            tm.pick3_stage = 1u;
        } else if (tm.pick3_stage == 2u && state_word == 6u) {
            // Player just confirmed Pick #3!
            const u16 cand = bus.read16(partner_base + kOffCharId2);
            if (is_same_char_group(cand, tm.members[0].char_id) ||
                is_same_char_group(cand, tm.members[1].char_id)) {
                // Reject duplicate -> bounce back to active cursor
                tm.dup_warn_timer = 32u;
                bus.write8(kAddrSelectDoneMask, static_cast<u8>(done_mask & ~pbit));
                bus.write8(cur_base + 0x03u, 1u);
                bus.write16(cur_base + 0x04u, 4u);
            } else {
                tm.members[2].char_id     = cand;
                tm.members[2].alt_color   = bus.read8(partner_base + kOffAltColor);
                tm.members[2].green_hp    = kMaxHp;
                tm.members[2].red_hp      = kMaxHp;
                tm.members[2].initialized = 1u;

                // Restore Member #1 into HW Partner Slot so match starts with [Member #0, Member #1]
                // while Member #2 sits ready in the Reserve Bank!
                bus.write16(partner_base + kOffCharId2, tm.members[1].char_id);
                bus.write8(partner_base + kOffAltColor, tm.members[1].alt_color);
                bus.write16(mirror_addr_for(p, 1u), tm.members[1].char_id);

                tm.pick3_stage = 3u;
            }
        }
    }
}

void Mvc2TeamSystem::init_battle_teams(MemoryBus& bus) noexcept {
    for (int t = 0; t < 2; ++t) {
        auto& tm = state_.teams[static_cast<std::size_t>(t)];
        const u32 point_base   = kAddrPointBase[static_cast<std::size_t>(t)];
        const u32 partner_base = kAddrPartnerBase[static_cast<std::size_t>(t)];

        // Snapshot previous 3-member roster BEFORE overwriting members[0..1] so that in 1P Arcade
        // Mode, if the player promoted/tagged their 3rd fighter (e.g. Cyclops) into a hardware slot
        // in Stage 1, Stage 2+ preserves the exact original 3-character team instead of replacing
        // members[2] with a random fallback fighter!
        const auto prev_members = tm.members;

        const u16 hw_c0 = bus.read16(point_base + kOffCharId2);
        const u16 hw_c1 = bus.read16(partner_base + kOffCharId2);
        const bool is_solo_boss = (hw_c0 == kCharApocalypse || hw_c1 == kCharApocalypse);

        tm.members[0].char_id         = hw_c0;
        tm.members[0].alt_color       = bus.read8(point_base + kOffAltColor);
        tm.members[0].green_hp        = bus.read16(point_base + kOffFighterHp);
        tm.members[0].red_hp          = bus.read16(point_base + kOffFighterRedHp);
        tm.members[0].role            = static_cast<u8>(FighterRoleState::Point);
        tm.members[0].assist_cooldown = 0u;
        tm.members[0].red_regen_tick  = 0u;
        tm.members[0].initialized     = 1u;

        if (is_solo_boss) {
            // Apocalypse (0x10) is a solo boss fight: NEVER assign a 3rd CPU partner or promote
            // a living fighter into 0xFF4C00, otherwise defeating Apocalypse soft-locks the round!
            for (int m = 1; m < 3; ++m) {
                auto& bm = tm.members[static_cast<std::size_t>(m)];
                bm.char_id         = kCharApocalypse;
                bm.alt_color       = 0u;
                bm.is_shadow       = 0u;
                bm.green_hp        = 0u;
                bm.red_hp          = 0u;
                bm.role            = static_cast<u8>(FighterRoleState::Ko);
                bm.assist_cooldown = 0u;
                bm.red_regen_tick  = 0u;
                bm.initialized     = 1u;
            }
        } else {
            tm.members[1].char_id         = hw_c1;
            tm.members[1].alt_color       = bus.read8(partner_base + kOffAltColor);
            tm.members[1].green_hp        = bus.read16(partner_base + kOffFighterHp);
            tm.members[1].red_hp          = bus.read16(partner_base + kOffFighterRedHp);
            tm.members[1].role            = static_cast<u8>(FighterRoleState::Inactive);
            tm.members[1].assist_cooldown = 0u;
            tm.members[1].red_regen_tick  = 0u;
            tm.members[1].initialized     = 1u;

            // If player picked a 3-member team on Select Screen (pick3_stage == 3), preserve the exact
            // remaining member from prev_members[0..2] (even if members[2] was promoted into hw_c0/hw_c1
            // in the previous Arcade stage!). Otherwise (CPU team / Attract demo), pick a deterministic 3rd.
            bool kept_picked_member = false;
            if (tm.pick3_stage == 3u) {
                // Check slot 2 first (fast path when no promotion happened), then slots 0..1
                static constexpr std::array<std::size_t, 3> kSearchOrder = {2u, 1u, 0u};
                for (const std::size_t idx : kSearchOrder) {
                    const auto& cand = prev_members[idx];
                    if (cand.initialized != 0u && cand.char_id != hw_c0 && cand.char_id != hw_c1) {
                        tm.members[2].char_id   = cand.char_id;
                        tm.members[2].alt_color = cand.alt_color;
                        tm.members[2].is_shadow = cand.is_shadow;
                        kept_picked_member = true;
                        break;
                    }
                }
            }
            if (!kept_picked_member) {
                tm.members[2].char_id   = pick_distinct_fallback_char(hw_c0, hw_c1, t);
                tm.members[2].alt_color = static_cast<u8>(t);
                tm.members[2].is_shadow = 0u;
            }
            tm.members[2].green_hp        = kMaxHp;
            tm.members[2].red_hp          = kMaxHp;
            tm.members[2].role            = static_cast<u8>(FighterRoleState::Inactive);
            tm.members[2].assist_cooldown = 0u;
            tm.members[2].red_regen_tick  = 0u;
            tm.members[2].initialized     = 1u;

            // Spec 028 (MvC2 Quick Order Select): fallback when entering round_state==0x08 directly
            // (normal gameplay already applies vs_order_pick at round_state < 0x08 before sub_00FEB2).
            if (tm.vs_order_pick == 1u || tm.vs_order_pick == 2u) {
                const u8 pick = tm.vs_order_pick;
                std::swap(tm.members[0], tm.members[pick]);
                tm.members[0].role = static_cast<u8>(FighterRoleState::Point);
                tm.members[1].role = static_cast<u8>(FighterRoleState::Inactive);
                tm.members[2].role = static_cast<u8>(FighterRoleState::Inactive);

                auto refresh_hw_slot = [&](u32 sbase, u8 mem_idx, u8 slot_role, u32 default_cram) noexcept {
                    const auto& m = tm.members[mem_idx];
                    const u16 cid = m.char_id;
                    bus.write16(sbase + kOffCharId2, cid);
                    bus.write8(sbase + kOffAltColor, m.alt_color);
                    bus.write8(sbase + kOffSpriteBank, bus.read8(kRomTblSpriteBank + static_cast<u32>(cid) + 1u));
                    bus.write32(sbase + kOffAnimTbl, bus.read32(kRomTblAnimPtr + static_cast<u32>(cid) * 2u));
                    bus.write32(sbase + kOffHitboxTbl, bus.read32(kRomTblHitboxPtr + static_cast<u32>(cid) * 2u));
                    bus.write8(sbase + kOffBodyWidth, static_cast<u8>(bus.read16(kRomTblBodyWidth + cid) & 0xFFu));
                    bus.write8(sbase + kOffWeightProp, static_cast<u8>(bus.read16(kRomTblWeightProp + cid) & 0xFFu));
                    const u16 bid = (cid == kCharZeroChunLi) ? kCharChunLi : cid;
                    const u32 cmask = 1u << (bid >> 1);
                    bus.write32(sbase + kOffCharMask, cmask);
                    bus.write8(sbase + kOffSideFlag, (cmask & 0x0007FE00u) != 0u ? 1u : 0u);
                    bus.write8(sbase + kOffArmorFlag, (cmask & 0x00000084u) != 0u ? 1u : 0u);
                    bus.write16(mirror_addr_for(t, slot_role), cid);
                    const u32 cptr = bus.read32(sbase + kOffCramPalPtr);
                    const u32 cdest = (cptr >= 0x914000u && cptr < 0x914400u) ? cptr : default_cram;
                    load_char_cram_palettes(bus, cdest, cid, m.alt_color);
                    (void)seed_sprite_frame(bus, sbase, cid, 0u);
                };
                refresh_hw_slot(point_base, 0u, 0u, (t == 0) ? 0x914180u : 0x9141E0u);
                refresh_hw_slot(partner_base, 1u, 1u, kAddrPartnerCram[static_cast<std::size_t>(t)]);
                bus.write16(point_base + kOffPartnerChar, tm.members[1].char_id);
                bus.write16(partner_base + kOffPartnerChar, tm.members[0].char_id);
                bus.write8(0x00FFFC65u, 0u);
            }
            tm.vs_order_pick = 0u;
        }

        tm.slot_member         = {0u, 1u};
        tm.point_index         = 0u;
        tm.active_assist_index = 0xFFu;
        tm.promo_timer         = 0u;
        tm.prev_point_220      = static_cast<u8>(bus.read8(point_base + kOffTeamSlotId) & 1u);
        tm.assist_hold_frames  = {0u, 0u};
        tm.assist_consumed     = {0u, 0u};
        tm.prev_assist_chord   = {0u, 0u};
        tm.assist_chord_swallow = {0u, 0u};
        tm.tag_pulse_frames    = 0u;
        tm.macro_3p_frames     = 0u;
        tm.macro_3k_frames     = 0u;
        tm.assist_timer        = 0u;
        tm.assist_prev_hp      = kMaxHp;
        tm.assist_was_hit      = 0u;
        tm.assist_dir          = static_cast<u8>(t == 0 ? 1u : 0u);

        // 008: fresh Team Hyper state & clean virtual Partner 2 RAM for this battle.
        tm.team_hyper_active          = 0u;
        tm.team_hyper_flash_timer     = 0u;
        tm.team_hyper_participants    = 0u;
        tm.team_hyper_p2_active       = 0u;
        tm.team_hyper_enter_frames    = 0u;
        tm.team_hyper_leap_out_frames = 0u;
        tm.team_hyper_hit_count    = 0u;
        tm.team_hyper_prev_opp_hp  = static_cast<u16>(bus.read16(kAddrPointBase[static_cast<std::size_t>(1 - t)] + kOffFighterHp));
        tm.team_hyper_prev_chord   = 0u;
        tm.team_hyper_exit_timer   = 0u;
        tm.team_hyper_partner_frames = 0u;
        tm.team_hyper_p2_attack_frames = 0u;
        tm.team_hyper_point_frames = 0u;
        tm.team_hyper_p2_member    = 0xFFu;
        tm.team_hyper_p2_cram_frames = 0u;
        tm.team_hyper_p2_cram_saved  = 0u;
        tm.ext_cram_backup.fill(0u);
        tm.orphan_partner_frames   = 0u;
        tm.team_hyper_chord_buf    = {0u, 0u};
        const u32 ext_base = kAddrExtPartnerBase[static_cast<std::size_t>(t)];
        for (u32 off = 0u; off < 0x0800u; off += 4u) {
            bus.write32(ext_base + off, 0u);
        }
    }
    state_.battle_initialized = 1u;
}

void Mvc2TeamSystem::pre_frame(MemoryBus& bus) noexcept {
    if (mode_ != TeamMode::Mvc2_3v3) {
        state_.in_char_select = 0u;
        state_.in_battle = 0u;
        return;
    }

    const u16 game_mode = bus.read16(kAddrGameMode);
    if (game_mode == 0x0004u) {
        state_.in_battle = 0u;
        state_.battle_initialized = 0u;
        const u16 sub_phase = bus.read16(kAddrSelectSubPhase);
        const u16 loop_st   = bus.read16(kAddrSelectLoop);
        state_.in_char_select = (sub_phase == 2u && loop_st == 0u) ? 1u : 0u;
        if (state_.in_char_select != 0u) {
            state_.vs_screen_frames = 0u;
            handle_char_select_pre(bus);
        } else if (sub_phase == 2u && loop_st == 2u) {
            state_.vs_screen_frames = 0u;
            // On Stage Map entry, L_00AE06 sets 0x00FF5140 = 1 (P1 visible, P2 hidden until L_00AE4E
            // sets it to 2 after 62 frames). Promoting 1 -> 2 immediately reveals P2's standing
            // fighters on Frame 1 alongside P1 (and re-triggers P1's Bank 0x32 poses) while leaving
            // Capcom's original Stage Map timers ($8/$12 at 0x00FF5148/0x00FF5152) 100% untouched!
            if (bus.read8(0x00FF5140u) == 1u) {
                bus.write8(0x00FF5140u, 2u);
                u32 node = bus.read32(0x00FFDF00u);
                for (int guard = 0; guard < 64 && node >= 0x00FF4000u && node < 0x00FFFF00u; ++guard) {
                    if (bus.read16(node + 0x24u) == 0x0044u &&
                        bus.read8(node + 0x26u) == 0x00u &&
                        bus.read16(node + 0x04u) == 0x0002u &&
                        bus.read16(node + 0x06u) == 0x0004u) {
                        bus.write16(node + 0x06u, 0x0002u);
                    }
                    node = bus.read32(node + 0x2Cu);
                }
            }
            // Enforce Stage Map standing fighter X offsets via Capcom's sub_04B7D0 ROM base tables
            // (0x04B83A + 0x04B84A): P1 +20px inward; on P2 keep top fighter (slot 0) untouched
            // and pull outer fighter (slot 2) -26px left so it never clips the right screen edge!
            if (bus.read8(0x00FF5140u) == 2u) {
                u32 node = bus.read32(0x00FFDF00u);
                for (int guard = 0; guard < 64 && node >= 0x00FF4000u && node < 0x00FFFF00u; ++guard) {
                    if (bus.read16(node + 0x24u) == 0x0044u &&
                        bus.read8(node + 0x26u) == 0x00u &&
                        bus.read16(node + 0x04u) == 0x0002u) {
                        const u16 cid = bus.read16(node + 0x52u);
                        if (cid <= 0x0024u && cid != 0x0010u && (cid & 1u) == 0u) {
                            const u8 side = bus.read8(node + 0x02u);
                            const u8 slot = bus.read8(node + 0x27u);
                            const i16 shift_px = (side == 0u)
                                ? ((slot != 0u) ? static_cast<i16>(28) : static_cast<i16>(20))
                                : ((slot != 0u) ? static_cast<i16>(-44) : static_cast<i16>(0));
                            if (shift_px != 0) {
                                const u32 tbl_off = static_cast<u32>(slot) * 2u + (side != 0u ? 8u : 0u);
                                const i16 base_x = static_cast<i16>(bus.read16(0x0004B83Au + tbl_off));
                                i16 char_dx = static_cast<i16>(bus.read16(0x0004B84Au + cid));
                                if (side != 0u) char_dx = static_cast<i16>(-char_dx);
                                const i16 target_x = static_cast<i16>(base_x + char_dx + shift_px);
                                bus.write16(node + 0x0Cu, static_cast<u16>(target_x));
                            }
                        }
                    }
                    node = bus.read32(node + 0x2Cu);
                }
            }
        } else if (sub_phase == 2u && loop_st >= 4u) {
            if (state_.vs_screen_frames < 255u) {
                ++state_.vs_screen_frames;
            }
            // Spec 028 (MvC2 Quick Order Select): holding LB/LK picks Member #2 as Point,
            // holding LT/MK picks Member #3 as Point during the 3v3 VS screen!
            const u8 active_p = bus.read8(kAddrActivePlayers);
            for (int t = 0; t < 2; ++t) {
                if ((active_p & static_cast<u8>(1u << t)) == 0u) continue;
                const auto& pinp = player_input_for(bus, t);
                auto& tm = state_.teams[static_cast<std::size_t>(t)];
                if (pinp.assist1 || pinp.lk) {
                    tm.vs_order_pick = 1u;
                } else if (pinp.assist2 || pinp.mk) {
                    tm.vs_order_pick = 2u;
                } else {
                    tm.vs_order_pick = 0u;
                }
            }
        } else {
            state_.vs_screen_frames = 0u;
        }
        return;
    }

    state_.in_char_select = 0u;
    state_.vs_screen_frames = 0u;

    const u8 round_state = bus.read8(kAddrRoundState);
    // Spec 028: Apply 3v3 VS Quick Order Select at the very start of Battle loading (round_state < 0x08)
    // BEFORE Capcom's sub_00FEB2 builds the fighter sprite/animation/palette tables for the round!
    if (game_mode == 0x0008u && round_state < 0x08u && state_.battle_initialized == 0u) {
        for (int t = 0; t < 2; ++t) {
            auto& tm = state_.teams[static_cast<std::size_t>(t)];
            if (tm.vs_order_pick != 1u && tm.vs_order_pick != 2u) continue;
            const u32 point_base   = kAddrPointBase[static_cast<std::size_t>(t)];
            const u32 partner_base = kAddrPartnerBase[static_cast<std::size_t>(t)];
            const u16 hw_c0 = bus.read16(point_base + kOffCharId2);
            const u16 hw_c1 = bus.read16(partner_base + kOffCharId2);
            if (hw_c0 == kCharApocalypse || hw_c1 == kCharApocalypse) {
                tm.vs_order_pick = 0u;
                continue;
            }
            tm.members[0].char_id   = hw_c0;
            tm.members[0].alt_color = bus.read8(point_base + kOffAltColor);
            tm.members[1].char_id   = hw_c1;
            tm.members[1].alt_color = bus.read8(partner_base + kOffAltColor);
            const u8 pick = tm.vs_order_pick;
            if (pick == 1u || (pick == 2u && tm.members[2].initialized != 0u)) {
                std::swap(tm.members[0], tm.members[pick]);
                bus.write16(point_base + kOffCharId2, tm.members[0].char_id);
                bus.write8(point_base + kOffAltColor, tm.members[0].alt_color);
                bus.write16(mirror_addr_for(t, 0u), tm.members[0].char_id);
                bus.write16(partner_base + kOffCharId2, tm.members[1].char_id);
                bus.write8(partner_base + kOffAltColor, tm.members[1].alt_color);
                bus.write16(mirror_addr_for(t, 1u), tm.members[1].char_id);
            }
            tm.vs_order_pick = 0u;
        }
    }
    if (game_mode == 0x0008u && round_state == 0x08u) {
        if (state_.battle_initialized == 0u) {
            init_battle_teams(bus);
        }
        state_.in_battle = 1u;
        handle_battle_inputs_pre(bus);

        // 008: sample opponent HP at frame start so post_frame scales only this frame's damage,
        // and keep Team Hyper partners' $48/$4A clean BEFORE step_frame so spawned helpers (e.g.
        // Sabretooth's Birdy at 059ECA) always inherit the proper 3-palette offset ($4A=0xFF).
        for (int t = 0; t < 2; ++t) {
            auto& tm = state_.teams[static_cast<std::size_t>(t)];
            if (tm.team_hyper_active != 0u) {
                tm.team_hyper_prev_opp_hp = static_cast<u16>(
                    bus.read16(kAddrPointBase[static_cast<std::size_t>(1 - t)] + kOffFighterHp));
                const u32 p1_base = kAddrPartnerBase[static_cast<std::size_t>(t)];
                if (bus.read8(p1_base + kOffActive) != 0u) {
                    bus.write8(p1_base + kOffPaletteSlot, (t == 0) ? 6u : 9u);
                    bus.write8(p1_base + kOffPaletteFlag, 0xFFu);
                }
                if (tm.team_hyper_p2_active != 0u) {
                    const u32 p2_base = kAddrExtPartnerBase[static_cast<std::size_t>(t)];
                    if (bus.read8(p2_base + kOffActive) != 0u) {
                        bus.write8(p2_base + kOffPaletteSlot,
                                   (t == 0) ? kPaletteSlotP1Partner2 : kPaletteSlotP2Partner2);
                        bus.write8(p2_base + kOffPaletteFlag, 0xFFu);
                    }
                }
            }
        }
        if (debug::machine_trace().enabled()) {
            const u64 frame = debug::machine_trace().last_frame();
            for (int t = 0; t < 2; ++t) {
                trace_fighter_group(frame, bus, t);
                trace_team_state(frame, t, state_.teams[static_cast<std::size_t>(t)], active_assist_mask());
            }
        }
    } else {
        // Round ended / intro / KO transition -> cleanly dismiss any active assist
        for (int t = 0; t < 2; ++t) {
            auto& tm = state_.teams[static_cast<std::size_t>(t)];
            if (tm.active_assist_index < 3u) {
                const u32 partner_base = kAddrPartnerBase[static_cast<std::size_t>(t)];
                deactivate_partner_slot(bus, partner_base, bus.read16(partner_base + kOffGroundY));
                tm.active_assist_index = 0xFFu;
            }
            tm.assist_hold_frames = {0u, 0u};
            tm.assist_consumed    = {0u, 0u};
            tm.prev_assist_chord  = {0u, 0u};
            tm.tag_pulse_frames   = 0u;
            tm.macro_3p_frames    = 0u;
            tm.macro_3k_frames    = 0u;
            tm.team_hyper_active          = 0u;
            tm.team_hyper_flash_timer     = 0u;
            tm.team_hyper_enter_frames    = 0u;
            tm.team_hyper_leap_out_frames = 0u;
            tm.team_hyper_prev_chord      = 0u;
            tm.orphan_partner_frames   = 0u;
            tm.team_hyper_chord_buf    = {0u, 0u};
            if (tm.team_hyper_p2_active != 0u) {
                const u32 ext_base = kAddrExtPartnerBase[static_cast<std::size_t>(t)];
                bus.write8(ext_base + kOffActive, 0u);
                bus.write8(ext_base + kOffVisible, 0u);
                bus.write8(ext_base + 0x0001u, 0u);
                despawn_vfx_owned_by(bus, ext_base);
                tm.team_hyper_p2_active = 0u;
            }
            despawn_vfx_owned_by(bus, kAddrPartnerBase[static_cast<std::size_t>(t)]);
            // If the round ended (KO / victory) while Virtual Partner 2 had borrowed the stage's
            // OBJ palette block (e.g. Jungle waterfall mist & left fern in Pal 28..30), restore
            // the original stage palettes immediately so Round 2 never inherits Partner 2's colors!
            if (tm.team_hyper_p2_cram_saved != 0u) {
                const u32 ext_cram = kAddrExtPartnerCram[static_cast<std::size_t>(t)];
                for (u32 i = 0u; i < 48u; ++i) {
                    bus.write16(ext_cram + i * 2u,
                                static_cast<u16>(0xF000u | (tm.ext_cram_backup[i] & 0x0FFFu)));
                }
                tm.team_hyper_p2_cram_saved  = 0u;
                tm.team_hyper_p2_cram_frames = 0u;
            }
        }
        state_.in_battle = 0u;
        if (game_mode != 0x0008u) {
            state_.battle_initialized = 0u;
        }
    }
}

void Mvc2TeamSystem::post_frame(MemoryBus& bus) noexcept {
    if (mode_ != TeamMode::Mvc2_3v3) return;

    const u16 game_mode = bus.read16(kAddrGameMode);
    if (game_mode == 0x0004u && state_.in_char_select != 0u) {
        handle_char_select_post(bus);
        return;
    }

    if (state_.in_battle == 0u) return;

    const u8 round_state = bus.read8(kAddrRoundState);
    if (game_mode != 0x0008u || round_state != 0x08u) {
        state_.in_battle = 0u;
        return;
    }

    // Live 3v3 battle sync: sub_010250 swap detection, Assist FSM, HP mirror, off-screen regen, & 3-Member KO promotion!
    for (int t = 0; t < 2; ++t) {
        auto& tm = state_.teams[static_cast<std::size_t>(t)];
        if (tm.promo_timer > 0u) --tm.promo_timer;

        const u32 point_base   = kAddrPointBase[static_cast<std::size_t>(t)];
        const u32 partner_base = kAddrPartnerBase[static_cast<std::size_t>(t)];

        // 1. Detect Capcom native Point <-> Partner swap (sub_010250 toggles $220 on Point!)
        const u8 cur_point_220 = static_cast<u8>(bus.read8(point_base + kOffTeamSlotId) & 1u);
        if (cur_point_220 != tm.prev_point_220) {
            std::swap(tm.slot_member[0], tm.slot_member[1]);
            // The native tag moves character data between the two HW slots (sub_010250 swaps
            // $220/$210/$21A and re-derives $52 from the 0xFF50B0..B6 mirror), so trust the
            // hardware char ids instead of the swapped bookkeeping: otherwise the partner slot
            // keeps a stale member index and the next Assist call summons the wrong fighter
            // (e.g. re-summoning the Point that was just tagged in).
            const u8 hw_point_m = member_for_char(tm, bus.read16(point_base + kOffCharId2));
            const u8 hw_partner_m = member_for_char(tm, bus.read16(partner_base + kOffCharId2));
            if (hw_point_m < 3u) tm.slot_member[0] = hw_point_m;
            if (hw_partner_m < 3u && hw_partner_m != tm.slot_member[0]) tm.slot_member[1] = hw_partner_m;
            tm.point_index    = tm.slot_member[0];
            tm.prev_point_220 = cur_point_220;
            tm.tag_pulse_frames = 0u; // Native Tag-In swap confirmed by sub_010250
            // Clear any transient TagOut/TagIn role markers (never clobber an active Assist role!)
            if (tm.slot_member[0] < 3u && tm.active_assist_index != tm.slot_member[0]) {
                tm.members[tm.slot_member[0]].role = static_cast<u8>(FighterRoleState::Point);
            }
            if (tm.slot_member[1] < 3u && tm.active_assist_index != tm.slot_member[1] &&
                tm.members[tm.slot_member[1]].green_hp > 0u) {
                tm.members[tm.slot_member[1]].role = static_cast<u8>(FighterRoleState::Inactive);
            }
            // Clear Capcom's HUD name latch (0xFFFC65 = 0) so sub_006B8E redraws Bar 1 & Bar 2
            // names to match the active Point & Partner 1 (eliminates duplicate names in 3v3!).
            bus.write8(0x00FFFC65u, 0u);
        }

        // 1b. Track whether Point is currently executing a paid 1-bar Hyper ($257 != 0 seen while
        //     $A0 == 0x2A) so pressing LB+LT mid-Hyper brings in both remaining partners for 2 bars.
        if (tm.team_hyper_active == 0u) {
            if (bus.read8(point_base + 0x0257u) != 0u) {
                tm.point_hyper_paid = 1u;
            } else if (bus.read8(point_base + kOffActionState) != 0x2Au) {
                tm.point_hyper_paid = 0u;
            }
        }

        // 1c. Promote Capcom's native Variable Combination (QCF + HP+HK -> $259 == 0x08) into our
        //     2-character Team Hyper ($259 = 0x00 for Point) BEFORE sub_011470 runs so ALL 19
        //     characters play their iconic Hyper startup animation & voice ("Let's go, bub!",
        //     "Messatsu!", "Mega Optic Blast!", etc.) + 44f 2-character orange bar + Partner jump-in!
        if (tm.team_hyper_active == 0u &&
            tm.active_assist_index == 0xFFu &&
            bus.read8(partner_base + kOffActive) == 0u &&
            bus.read8(point_base + kOffActionState) == 0x2Au &&
            bus.read8(point_base + kOffSpecialFlag) == 0x08u &&
            bus.read8(point_base + 0x0257u) == 0u &&
            bus.read8(point_base + kOffSuperLevel) >= 2u &&
            living_count(t) >= 2) {
            launch_team_hyper_combo(bus, t, 2u);
        }

        // 2. Step Assist FSM first (so 1.35x punish damage & KO state are reflected before HP sync)
        update_assist_fsm_post(bus, t);

        // 2b. 008: Team Hyper damage scaling, hitstun decay and partner leap-out/exit.
        update_team_hyper_post(bus, t);

        // 2c. Orphaned partner watchdog: if the hardware partner slot remains active on-screen
        //     outside any Assist, Team Hyper, or active Tag-In/Out transition (e.g. interrupted
        //     combo/tag transition), cleanly dismiss it so a partner can never stay stuck on screen.
        if (tm.active_assist_index == 0xFFu && tm.team_hyper_active == 0u && tm.tag_pulse_frames == 0u) {
            if (bus.read8(partner_base + kOffActive) != 0u) {
                if (tm.orphan_partner_frames < 0xFFu) ++tm.orphan_partner_frames;
                const bool native_tag_busy =
                    (bus.read8(partner_base + kOffActionState) == 0x2Au) ||
                    (bus.read8(partner_base + kOffSpecialFlag) != 0u) ||
                    (bus.read16(point_base + kOffFighterHp) == 0u);
                if ((!native_tag_busy && tm.orphan_partner_frames >= 12u) ||
                    tm.orphan_partner_frames >= 120u) {
                    u16 ground_y = bus.read16(partner_base + kOffGroundY);
                    if (ground_y == 0u) ground_y = bus.read16(point_base + kOffGroundY);
                    deactivate_partner_slot(bus, partner_base, ground_y);
                    tm.orphan_partner_frames = 0u;
                }
            } else {
                tm.orphan_partner_frames = 0u;
            }
        } else {
            tm.orphan_partner_frames = 0u;
        }

        // 3. Sync Point (slot_member[0]) & Partner (slot_member[1]) HP / RedHP from HW structs
        const u16 hp_pt   = bus.read16(point_base + kOffFighterHp);
        const u16 red_pt  = bus.read16(point_base + kOffFighterRedHp);
        const u16 hp_pr   = bus.read16(partner_base + kOffFighterHp);
        const u16 red_pr  = bus.read16(partner_base + kOffFighterRedHp);

        const u8 m_pt = tm.slot_member[0];
        const u8 m_pr = tm.slot_member[1];

        if (m_pt < 3u) {
            tm.members[m_pt].green_hp = hp_pt;
            tm.members[m_pt].red_hp   = red_pt;
            tm.point_index            = m_pt;
            if (hp_pt == 0u) {
                tm.members[m_pt].role = static_cast<u8>(FighterRoleState::Ko);
            } else if (tm.tag_pulse_frames == 0u) {
                tm.members[m_pt].role = static_cast<u8>(FighterRoleState::Point);
            }
        }
        if (m_pr < 3u && tm.active_assist_index != m_pr) {
            tm.members[m_pr].green_hp = hp_pr;
            tm.members[m_pr].red_hp   = red_pr;
            if (hp_pr == 0u) {
                tm.members[m_pr].role = static_cast<u8>(FighterRoleState::Ko);
            } else if (tm.tag_pulse_frames == 0u) {
                tm.members[m_pr].role = static_cast<u8>(FighterRoleState::Inactive);
            }
        }

        // 4. Assist cooldown decay & passive off-screen red-HP recovery for benched 3rd member
        for (u8 m = 0u; m < 3u; ++m) {
            if (tm.members[m].assist_cooldown > 0u) --tm.members[m].assist_cooldown;
            if (m != m_pt && m != m_pr) {
                auto& bm = tm.members[m];
                if (bm.role != static_cast<u8>(FighterRoleState::Ko) &&
                    bm.green_hp > 0u && bm.green_hp < bm.red_hp) {
                    if (++bm.red_regen_tick >= 8u) {
                        bm.red_regen_tick = 0u;
                        ++bm.green_hp;
                    }
                }
            }
        }

        // 5. 3-Member KO Auto-Promotion:
        //    When Partner HW slot holds a KO'd fighter while Point is alive and no Assist is on-screen,
        //    load the living benched 3rd fighter into Partner HW slot so Capcom's native sub_00E3FC KO-swap
        //    or manual Tag-In seamlessly brings in Member #3 without ending the round early!
        const bool is_apocalypse_boss = (bus.read16(point_base + kOffCharId2) == kCharApocalypse);
        if (!is_apocalypse_boss && hp_pr == 0u && hp_pt > 0u && tm.active_assist_index == 0xFFu &&
            bus.read8(partner_base + kOffActive) == 0u) {
            for (u8 m = 0u; m < 3u; ++m) {
                if (m != m_pt && m != m_pr &&
                    tm.members[m].role != static_cast<u8>(FighterRoleState::Ko) &&
                    tm.members[m].green_hp > 0u) {
                    load_member_into_partner_slot(bus, t, m);
                    break;
                }
            }
        }
        // Capture the stage's clean, un-flashed original OBJ palettes (0x914300 / 0x914360)
        // once at the calm start of the round (outside Super Freeze / Team Hyper) so subsequent
        // Triple Hypers triggered mid-flash NEVER snapshot white-blue Super Flash colors!
        if (tm.team_hyper_p2_cram_saved == 0u &&
            tm.team_hyper_active == 0u &&
            tm.team_hyper_p2_cram_frames == 0u &&
            bus.read8(0x00FF500Au) == 0u) {
            const u32 ext_cram = kAddrExtPartnerCram[static_cast<std::size_t>(t)];
            for (u32 i = 0u; i < 48u; ++i) {
                tm.ext_cram_backup[i] = bus.read16(ext_cram + i * 2u);
            }
            tm.team_hyper_p2_cram_saved = 1u;
        }

        // Keep Partner 1's Pal 0 (body, +0x00) cleanly stamped during Team Hyper so overlapping
        // Super Flash / Hyper VFX tint writes never turn Partner 1's body purple/corrupt (leaving
        // Pal 1 & Pal 2 untouched for dynamic beams like Cyclops Mega Optic Blast).
        if (tm.team_hyper_active != 0u && tm.slot_member[1] < 3u) {
            const u32 p1_cram = kAddrPartnerCram[static_cast<std::size_t>(t)];
            const auto& p1m = tm.members[tm.slot_member[1]];
            const u32 pal_base = (p1m.char_id <= 0x0024u && (p1m.char_id & 1u) == 0u)
                ? bus.read32(kRomTblPalettes + static_cast<u32>(p1m.char_id) * 2u) : 0u;
            if (pal_base != 0u && pal_base < 0x3F0000u) {
                const u32 src_addr = pal_base + (p1m.alt_color != 0u ? 0x60u : 0u);
                for (u32 i = 0u; i < 16u; ++i) {
                    const u16 s0 = bus.read16(src_addr + i * 2u);
                    bus.write16(p1_cram + i * 2u, static_cast<u16>(0xF000u | (s0 & 0x0FFFu)));
                }
            }
        }

        // Keep Virtual Partner 2's Pal 0 (body, +0x00) and Pal 2 (helper e.g. Birdy, +0x40)
        // freshly stamped AFTER Capcom's step_frame so Super Flash / Hyper VFX writes to 0x914300/
        // 0x914340/0x914360 never corrupt Partner 2 or Birdy. For Sabretooth (0x0A), also refresh
        // Pal 1 (+0x20, Birdy's gun & bullets) so her projectiles never turn black/cyan; leave
        // Pal 1 untouched for dynamic beam Hypers (Magneto, Cyclops).
        if (tm.team_hyper_p2_cram_frames > 0u && tm.team_hyper_p2_member < 3u) {
            const u32 ext_cram = kAddrExtPartnerCram[static_cast<std::size_t>(t)];
            const auto& p2m = tm.members[tm.team_hyper_p2_member];
            const u32 pal_base = (p2m.char_id <= 0x0024u && (p2m.char_id & 1u) == 0u)
                ? bus.read32(kRomTblPalettes + static_cast<u32>(p2m.char_id) * 2u) : 0u;
            if (pal_base != 0u && pal_base < 0x3F0000u) {
                const u32 src_addr = pal_base + (p2m.alt_color != 0u ? 0x60u : 0u);
                for (u32 i = 0u; i < 16u; ++i) {
                    const u16 s0 = bus.read16(src_addr + i * 2u);
                    bus.write16(ext_cram + i * 2u, static_cast<u16>(0xF000u | (s0 & 0x0FFFu)));
                    if (p2m.char_id == 0x000Au) { // Sabretooth: Birdy gun & bullet VFX palette
                        const u16 s1 = bus.read16(src_addr + 0x20u + i * 2u);
                        bus.write16(ext_cram + 0x20u + i * 2u, static_cast<u16>(0xF000u | (s1 & 0x0FFFu)));
                    }
                    if (p2m.char_id != kCharRogue) {
                        const u16 s2 = bus.read16(src_addr + 0x40u + i * 2u);
                        bus.write16(ext_cram + 0x40u + i * 2u, static_cast<u16>(0xF000u | (s2 & 0x0FFFu)));
                    }
                }
            }
            if (tm.team_hyper_p2_active == 0u) {
                if (--tm.team_hyper_p2_cram_frames == 0u && tm.team_hyper_p2_cram_saved != 0u) {
                    // Restore the stage's clean original OBJ palettes (e.g. TV Studio floodlights/cameraman)
                    // Keep team_hyper_p2_cram_saved == 1 for the whole match so future Triples reuse
                    // the clean round-start snapshot instead of capturing mid-Super-Freeze flash colors!
                    for (u32 i = 0u; i < 48u; ++i) {
                        bus.write16(ext_cram + i * 2u,
                                    static_cast<u16>(0xF000u | (tm.ext_cram_backup[i] & 0x0FFFu)));
                    }
                }
            }
        }

        // Never allow a Point fighter outside Team Hyper to carry a stale $259==0x0C VarCombo flag
        // (e.g. Zangief tagged in after Team Hyper would spin infinitely in L_03C8E6).
        if (tm.team_hyper_active == 0u &&
            bus.read8(point_base + kOffSpecialFlag) == 0x0Cu) {
            bus.write8(point_base + kOffSpecialFlag, 0x08u);
        }

        // Clear stuck $257 ("in Super Flash") flag on Point if Point is no longer in $A0==0x2A
        // (e.g. Cyclops Mega Optic Blast cancelled into Triple Hyper before sub_01156E ran).
        if (bus.read8(point_base + kOffActionState) != 0x2Au &&
            bus.read8(point_base + 0x0257u) != 0u) {
            bus.write8(point_base + 0x0257u, 0u);
        }
    }

    // Restore Capcom's battle HUD OBJ sprite counts ($7A9C/$7A9E/$7AA0(A5) = 0xFFFA9C..A0,
    // verified at 003D22 / 011574 / 0115DA) AND full CRAM brightness (0xF000 across all 4
    // palette pages, matching sub_009B10) if a cancelled Super or Virtual Partner 2 Hyper
    // left them dimmed/cleared after all Super Flashes & Team Hypers have finished.
    const bool any_team_hyper = (state_.teams[0].team_hyper_active != 0u ||
                                 state_.teams[1].team_hyper_active != 0u);
    const bool any_point_super = (bus.read8(kAddrPointBase[0] + 0x0257u) != 0u ||
                                  bus.read8(kAddrPointBase[1] + 0x0257u) != 0u);
    const bool live_human_battle =
        (bus.read8(kAddrInGame) == 1u) &&
        (bus.read8(kAddrActivePlayers) != 0u) &&
        (bus.read8(kAddrPointBase[0] + kOffActive) != 0u) &&
        (bus.read8(kAddrPointBase[1] + kOffActive) != 0u) &&
        (bus.read8(0x00FF500Au) == 0u);
    if (live_human_battle && !any_team_hyper && !any_point_super && bus.read16(0xFFFA9Cu) == 0u) {
        bus.write16(0xFFFA9Cu, 0x0087u);
        bus.write16(0xFFFA9Eu, 0x002Du);
        bus.write16(0xFFFAA0u, 0x0038u);
        for (u32 addr = 0x914000u; addr < 0x915000u; addr += 2u) {
            const u16 cur = bus.read16(addr);
            if ((cur & 0xF000u) != 0xF000u) {
                bus.write16(addr, static_cast<u16>(0xF000u | (cur & 0x0FFFu)));
            }
        }
    }

    if (debug::machine_trace().enabled()) {
        const u64 frame = debug::machine_trace().last_frame();
        for (int t = 0; t < 2; ++t) {
            trace_fighter_group(frame, bus, t);
            trace_team_state(frame, t, state_.teams[static_cast<std::size_t>(t)], active_assist_mask());
        }
    }
}

bool Mvc2TeamSystem::needs_overlay() const noexcept {
    if (mode_ != TeamMode::Mvc2_3v3) return false;
    return state_.in_char_select != 0u;
}

void Mvc2TeamSystem::render_overlay_rgba(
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

    // 1. Character Select 3-Pick Team Strip & Prompt (Spec 022 XMVSF Arcade Typography)
    if (state_.in_char_select != 0u) {
        const int w_3v3  = measure_xmvsf_arcade_text_w("3V3", 1);
        const int w_rest = measure_xmvsf_arcade_text_w("TEAM SELECT", 1);
        const int gap    = 6;
        const int total_w = w_3v3 + gap + w_rest;
        const int hx = (canvas_w - total_w) / 2;
        draw_xmvsf_speed_bars(out_rgba, canvas_w, canvas_h, hx - 6, 11, total_w + 12, true, 235u, true);
        draw_xmvsf_arcade_text(out_rgba, canvas_w, canvas_h, hx,                2, "3V3",         ArcadeTextPalette::ElectricCyan, 1, -1, 255u);
        draw_xmvsf_arcade_text(out_rgba, canvas_w, canvas_h, hx + w_3v3 + gap,  2, "TEAM SELECT", ArcadeTextPalette::GoldFire,     1, -1, 255u);

        for (int p = 0; p < 2; ++p) {
            const auto& tm = state_.teams[static_cast<std::size_t>(p)];
            constexpr int kCardStep = 38;
            constexpr int kCardW    = 36;
            constexpr int kCardY    = 2;
            const int strip_x0 = (p == 0) ? (ox + 2) : (ox + kCps2NativeWidth - (kCardStep * 2 + kCardW) - 2);

            // Stylish Spec 022 numbers ('1', '2', '3') & '?' badges on the raised lightning-slash cards
            if (tm.pick3_stage > 0u || tm.members[0].char_id != 0u) {
                for (int slot = 0; slot < 3; ++slot) {
                    const bool filled = (slot == 0 && tm.pick3_stage >= 1u) ||
                                        (slot == 1 && tm.pick3_stage >= 1u) ||
                                        (slot == 2 && tm.pick3_stage >= 2u);
                    const int cx0 = strip_x0 + slot * kCardStep;
                    const char num_str[2] = {static_cast<char>('1' + slot), '\0'};
                    const bool active_pick3 = (slot == 2 && tm.pick3_stage == 2u);
                    const auto num_pal = active_pick3 ? ArcadeTextPalette::GoldFire : ArcadeTextPalette::ElectricCyan;
                    draw_xmvsf_arcade_text(out_rgba, canvas_w, canvas_h, cx0 + 4, kCardY + 2, num_str, num_pal, 1, -1, 255u);
                    if (!filled) {
                        draw_xmvsf_arcade_text(out_rgba, canvas_w, canvas_h, cx0 + 16, kCardY + 7, "?",
                                               active_pick3 ? ArcadeTextPalette::GoldFire : ArcadeTextPalette::ElectricCyan,
                                               1, -1, 255u);
                    }
                }
            }

            if (tm.pick3_stage == 0u) continue;

            // Stylish Spec 022 status callout directly beneath the raised lightning-slash cards (y=26)
            const int by = 26;
            const char* status_txt = (tm.dup_warn_timer > 0u) ? "PICK OTHER!"
                                   : ((tm.pick3_stage == 2u) ? "PICK 3RD!" : "3V3 READY!");
            const auto status_pal = (tm.dup_warn_timer > 0u || tm.pick3_stage == 2u)
                ? ArcadeTextPalette::GoldFire : ArcadeTextPalette::ElectricCyan;
            const int tw = measure_xmvsf_arcade_text_w(status_txt, 1);
            const int tx = (p == 0) ? (ox + 6) : (ox + kCps2NativeWidth - 6 - tw);
            draw_xmvsf_speed_bars(out_rgba, canvas_w, canvas_h, tx - 3, by + 9, tw + 6, p == 0, 225u);
            draw_xmvsf_arcade_text(out_rgba, canvas_w, canvas_h, tx, by, status_txt, status_pal, 1, -1, 255u);
        }
        return;
    }

    // 2. Live battle HUD & MvC2 Team Hyper Cut-In are rendered 100% natively into fb + live_pal
    //    via render_native_3v3_hud() so they pass through the CRT/Scanlines/Bilinear shader pipeline.
}

void Mvc2TeamSystem::render_native_3v3_hud(
    const MemoryBus& bus,
    std::span<const u8> gfx_4bpp,
    int width,
    int height,
    std::vector<u16>& fb,
    std::span<Rgba8, kCps2PaletteColors> live_pal,
    std::span<const u8> obj_mask,
    const CustomPaletteSystem* custom_palette) const noexcept {
    const bool in_stage_map =
        (bus.read16(kAddrGameMode) == 0x0004u) &&
        (bus.read16(kAddrSelectSubPhase) == 2u) &&
        (bus.read16(kAddrSelectLoop) == 2u) &&
        (bus.read16(kAddrPointBase[0] + kOffCharId2) != kCharApocalypse) &&
        (bus.read16(kAddrPartnerBase[0] + kOffCharId2) != kCharApocalypse) &&
        (bus.read16(kAddrPointBase[1] + kOffCharId2) != kCharApocalypse) &&
        (bus.read16(kAddrPartnerBase[1] + kOffCharId2) != kCharApocalypse);
    if (!in_stage_map) {
        stage_map_anim_tick_ = {0u, 0u};
    }
    if (mode_ != TeamMode::Mvc2_3v3 || (state_.in_battle == 0u && state_.in_char_select == 0u && !in_stage_map) || gfx_4bpp.empty()) return;
    if (width < kCps2NativeWidth || height < kCps2NativeHeight) return;
    const std::size_t expected_px = static_cast<std::size_t>(width) * static_cast<std::size_t>(height);
    if (fb.size() < expected_px) return;

    // Auto-hide during Attract Mode / Opening Intro / Title Screen (0xFF5100 != 1 or no active player joined).
    const u8 active_players = bus.read8(kAddrActivePlayers);
    if (bus.read8(kAddrInGame) != 1u || active_players == 0u) return;

    // ROM-verified Battle HUD portrait tile table (sub_00532C @ 0x00532C):
    // 3 horizontal 16x32 strips per char_id2 (0x00..0x24 even), base = 0x15400 + word[col], row stride = +0x10.
    constexpr u32 kRomTblHudPortraits = 0x000073F6u;
    constexpr u32 kHudPortTileBase    = 0x00015400u;

    // Unused high LUT slots in live_pal[0..255] (CPS-2 hardware uses 0..127, SecretRoster uses 248..251).
    constexpr u8 kPalPortBase = 240u; // 240=P1 A1 (or CutIn Point), 241=P1 A2 (or CutIn A1), 242=P2 A1 (or CutIn A2), 243=P2 A2
    constexpr u8 kPalHudBar   = 244u;
    constexpr u8 kPalHudBg    = 245u; // Capcom exact Point portrait royal-blue backdrop + Super Freeze band colors

    // Populate shared Capcom-styled 3rd life bar, gray ruler, name & mini-portrait palette (live_pal[244]).
    constexpr std::array<Rgba8, 16> kBarPalette = {{
        Rgba8{  0,   0,   0, 255}, // 0: Black outline / drop shadow
        Rgba8{ 40,   8,  16, 255}, // 1: Dark crimson-black empty bar / portrait backdrop
        Rgba8{ 64,  68,  76, 255}, // 2: Capcom ruler dark tick / deep bezel
        Rgba8{ 40, 176, 255, 255}, // 3: Capcom HUD name lower cyan-blue
        Rgba8{104, 236, 255, 255}, // 4: Capcom HUD name upper cyan / bright bezel
        Rgba8{ 48, 255,  48, 255}, // 5: Capcom Green HP highlight (top row, matches native bar #2)
        Rgba8{  0, 240,   0, 255}, // 6: Capcom Green HP core (vibrant arcade green)
        Rgba8{  0, 176,   0, 255}, // 7: Capcom Green HP bottom shade
        Rgba8{255,  80,  72, 255}, // 8: Recoverable Red HP highlight
        Rgba8{232,  24,  24, 255}, // 9: Recoverable Red HP core
        Rgba8{148, 152, 160, 255}, // 10: Capcom gray ruler base (underneath life bar)
        Rgba8{ 64, 248, 255, 255}, // 11: Active Assist Cyan glow
        Rgba8{255, 216,  48, 255}, // 12: Hold-Tag Gold charge
        Rgba8{240, 128,  32, 255}, // 13: Cooldown Amber bar
        Rgba8{148,  28,  36, 255}, // 14: KO Dark Crimson
        Rgba8{  0,   0,   0,   0}  // 15: Transparent
    }};
    for (std::size_t c = 0u; c < 16u; ++c) {
        live_pal[static_cast<std::size_t>(kPalHudBar) * 16u + c] = kBarPalette[c];
    }
    // Capcom exact Point portrait royal-blue backdrop (#1166FF alive, dimmed navy when KO)
    // + Super Freeze speed-line band colors (indices 2..5)
    live_pal[static_cast<std::size_t>(kPalHudBg) * 16u + 0u] = Rgba8{ 17, 102, 255, 255};
    live_pal[static_cast<std::size_t>(kPalHudBg) * 16u + 1u] = Rgba8{ 16,  36,  76, 255};
    live_pal[static_cast<std::size_t>(kPalHudBg) * 16u + 2u] = Rgba8{  8,  16,  52, 255}; // Cut-In midnight navy band
    live_pal[static_cast<std::size_t>(kPalHudBg) * 16u + 3u] = Rgba8{ 24,  76, 212, 255}; // Cut-In speed-line blue
    live_pal[static_cast<std::size_t>(kPalHudBg) * 16u + 4u] = Rgba8{ 96, 232, 255, 255}; // Cut-In speed-line electric cyan
    live_pal[static_cast<std::size_t>(kPalHudBg) * 16u + 5u] = Rgba8{255, 250, 224, 255}; // Cut-In speed-line white-gold flash

    const auto put_fb_raw = [&](int x, int y, u8 pal, u8 cidx) noexcept {
        if (x < 0 || x >= width || y < 0 || y >= height) return;
        const std::size_t pidx = static_cast<std::size_t>(y) * static_cast<std::size_t>(width) + static_cast<std::size_t>(x);
        fb[pidx] = static_cast<u16>((static_cast<u16>(pal) << 8u) | static_cast<u16>(cidx & 0x0Fu));
    };

    const auto put_fb = [&](int x, int y, u8 pal, u8 cidx) noexcept {
        if (x < 0 || x >= width || y < 0 || y >= height) return;
        const std::size_t pidx = static_cast<std::size_t>(y) * static_cast<std::size_t>(width) + static_cast<std::size_t>(x);
        // Authentic Capcom layer priority: fighters, projectiles, hitsparks, and combo counters
        // (OBJ sprites with bit 7 set in PpuRenderer::prio_buffer()) always pass IN FRONT of the
        // 3v3 HUD so Air Combos and Super Jumps are never obstructed!
        if (pidx < obj_mask.size() && (obj_mask[pidx] & 0x80u) != 0u) return;
        fb[pidx] = static_cast<u16>((static_cast<u16>(pal) << 8u) | static_cast<u16>(cidx & 0x0Fu));
    };

    const auto sample_tile_px = [&](u32 tile_code, int px, int py) noexcept -> u8 {
        const std::size_t off = static_cast<std::size_t>(tile_code) * 128u +
                                static_cast<std::size_t>(py) * 8u +
                                static_cast<std::size_t>(px >> 1);
        if (off >= gfx_4bpp.size()) return 15u;
        const u8 packed = gfx_4bpp[off];
        return (px & 1) ? static_cast<u8>((packed >> 4u) & 0x0Fu) : static_cast<u8>(packed & 0x0Fu);
    };

    const auto char_hud_name = [](u16 char_id2, bool is_shadow) noexcept -> const char* {
        switch (char_id2) {
            case 0x00u: return "WOLVERINE";
            case 0x02u: return "CYCLOPS";
            case 0x04u: return "STORM";
            case 0x06u: return "ROGUE";
            case 0x08u: return "GAMBIT";
            case 0x0Au: return "SABRETOOTH";
            case 0x0Cu: return "JUGGERNAUT";
            case 0x0Eu: return "MAGNETO";
            case 0x10u: return "APOCALYPSE";
            case 0x12u: return "RYU";
            case 0x14u: return "KEN";
            case 0x16u: return "CHUN-LI";
            case 0x18u: return "DHALSIM";
            case 0x1Au: return "ZANGIEF";
            case 0x1Cu: return "M.BISON";
            case 0x1Eu: return "AKUMA";
            case 0x20u: return is_shadow ? "SHADOW" : "CHARLIE";
            case 0x22u: return "CAMMY";
            case 0x24u: return "Z.CHUN-LI";
            default:    return "FIGHTER";
        }
    };

    const auto load_portrait_pal = [&](const TeamMember& mem, u8 pal_slot, bool dim_ko) noexcept {
        const std::size_t pal_off = static_cast<std::size_t>(pal_slot) * 16u;
        u32 pal_base = 0u;
        if (mem.char_id <= 0x0024u && (mem.char_id & 1u) == 0u) {
            pal_base = bus.read32(kRomTblPalettes + static_cast<u32>(mem.char_id) * 2u);
        }
        const bool has_rom_pal = (pal_base != 0u && pal_base < 0x3F0000u);
        const u32 src_pal_addr = has_rom_pal ? (pal_base + (mem.alt_color != 0u ? 0x60u : 0u)) : 0u;

        for (u32 c = 0u; c < 16u; ++c) {
            if (c == 15u) {
                live_pal[pal_off + c] = Rgba8{0, 0, 0, 0};
                continue;
            }
            Rgba8 col{};
            if (has_rom_pal) {
                const u16 word = bus.read16(src_pal_addr + c * 2u);
                col = decode_cps2_color(static_cast<u16>(0xF000u | (word & 0x0FFFu)), false);
            } else {
                const u8 v = static_cast<u8>(24u + c * 15u);
                col = Rgba8{v, v, static_cast<u8>(std::min<u32>(255u, static_cast<u32>(v) + 20u)), 255u};
            }

            if (mem.is_shadow != 0u) {
                const int lum = (static_cast<int>(col.r) * 77 + static_cast<int>(col.g) * 150 + static_cast<int>(col.b) * 29) >> 8;
                if (col.r >= 210u && col.g >= 210u && col.b >= 190u) {
                    col = Rgba8{255, 224, 64, 255};
                } else if (lum >= 150) {
                    col = Rgba8{
                        static_cast<u8>(lum / 5),
                        static_cast<u8>(lum / 4),
                        static_cast<u8>(std::min(255, (lum * 3) / 5 + 16)),
                        255
                    };
                } else {
                    col = Rgba8{
                        static_cast<u8>(lum / 7),
                        static_cast<u8>(lum / 6),
                        static_cast<u8>(std::min(255, lum / 3 + 8)),
                        255
                    };
                }
            }

            if (dim_ko) {
                const int lum = (static_cast<int>(col.r) * 77 + static_cast<int>(col.g) * 150 + static_cast<int>(col.b) * 29) >> 8;
                const u8 g = static_cast<u8>((lum * 2) / 5);
                col = Rgba8{g, g, g, 255};
            }
            live_pal[pal_off + c] = col;
        }
    };

    const int ox = (width - kCps2NativeWidth) / 2;

    // Shared ROM Presentation Pose Renderer (Capcom's official Bank 0x32, Seq 0x06):
    // Used both for Pick #3's confirmation pose on 3v3 Character Select AND for the
    // 3rd fighter on both sides of the 1P Arcade / 2P Versus Stage Presentation Map!
    auto draw_rom_presentation_pose = [&](int team, u16 cid, u8 alt_color, u8 is_shadow,
                                          int foot_x, int foot_y, bool flip_x, u8 bright,
                                          u32 anim_tick, u8 dst_pal0, int min_y,
                                          bool protect_select_cursor) noexcept -> bool {
        if (cid > 0x0024u || (cid & 1u) != 0u) return false;
        const u32 root = bus.read32(kRomTblAnimFrames + static_cast<u32>(cid) * 2u);
        if (root < 0x00010000u || root >= 0x0037FF00u) return false;

        // Resolve Bank 0x32, Seq 0x06 (Capcom's Select/Stage-Map presentation animation!)
        // and advance keyframes using Capcom's exact per-keyframe durations until the final hold frame.
        u32 spr = 0u;
        const i32 bank32_s = static_cast<i32>(root) + static_cast<i32>(static_cast<i16>(bus.read16(root + 0x32u)));
        if (bank32_s >= 0x00010000 && bank32_s < 0x0037FF00) {
            const u32 bank32 = static_cast<u32>(bank32_s);
            const u32 seq = bank32 + static_cast<u32>(bus.read16(bank32 + 0x06u));
            if (seq >= 0x00010000u && seq + 16u < 0x0037FF00u) {
                u32 acc_ticks = 0u;
                for (u32 k = 0u; k < 24u; ++k) {
                    const u32 kf = seq + k * 16u;
                    if (kf + 8u >= 0x0037FF00u) break;
                    const u16 dur = bus.read16(kf + 2u);
                    const u32 cand_spr = bus.read32(kf + 4u);
                    if (cand_spr < 0x00010000u || cand_spr + 12u >= 0x0037FF00u) break;
                    spr = cand_spr;
                    if ((dur & 0x8000u) != 0u || dur == 0u) break; // Final pose hold!
                    acc_ticks += static_cast<u32>(dur);
                    if (anim_tick < acc_ticks) break;
                }
            }
        }
        // Fallback to Bank 0x00 standing idle if Bank 0x32 wasn't available
        if (spr == 0u) {
            const i32 bank_s = static_cast<i32>(root) + static_cast<i32>(static_cast<i16>(bus.read16(root)));
            if (bank_s < 0x00010000 || bank_s >= 0x0037FF00) return false;
            const u32 bank = static_cast<u32>(bank_s);
            const u32 seq = bank + static_cast<u32>(bus.read16(bank));
            if (seq < 0x00010000u || seq + 8u >= 0x0037FF00u) return false;
            spr = bus.read32(seq + 4u);
            if (spr < 0x00010000u || spr + 12u >= 0x0037FF00u) return false;
        }

        const int cnt = std::min<int>(40, static_cast<int>(bus.read16(spr + 4u)) + 1);
        const u32 pos_ptr = bus.read32(spr + 6u);
        if (pos_ptr < 0x00010000u || pos_ptr + 4u >= 0x0037FF00u) return false;
        const u16 pos_hdr = bus.read16(pos_ptr);
        const u32 bank_code_base = static_cast<u32>(bus.read8(kRomTblSpriteBank + cid + 1u) & 0x06u) << 15u;

        // Load fighter body palette (+ secondary claws palette for Wolverine) into host LUT
        const u32 pal_rom = bus.read32(kRomTblPalettes + static_cast<u32>(cid) * 2u) +
                            (alt_color != 0u ? 0x60u : 0u);
        const u16 bright_hi = static_cast<u16>(static_cast<u16>(bright) << 12u);
        for (u32 subp = 0u; subp < 2u; ++subp) {
            for (u32 c = 0u; c < 16u; ++c) {
                if (c == 15u) {
                    live_pal[static_cast<std::size_t>(dst_pal0 + subp) * 16u + c] = Rgba8{0, 0, 0, 0};
                    continue;
                }
                const u16 w = (pal_rom >= 0x00010000u && pal_rom + 0x40u < 0x00380000u)
                    ? bus.read16(pal_rom + (subp * 16u + c) * 2u) : 0x0888u;
                Rgba8 col = decode_cps2_color(static_cast<u16>(bright_hi | (w & 0x0FFFu)), false);
                if (is_shadow != 0u) {
                    const int lum = (static_cast<int>(col.r) * 77 + static_cast<int>(col.g) * 150 + static_cast<int>(col.b) * 29) >> 8;
                    col = Rgba8{static_cast<u8>(lum / 6), static_cast<u8>(lum / 5),
                                static_cast<u8>(std::min(255, (lum * 2) / 5 + 8)), 255u};
                }
                live_pal[static_cast<std::size_t>(dst_pal0 + subp) * 16u + c] = col;
            }
        }
        // Apply player's chosen custom color (C3..C6: BROWN/NOIR/VIOLET/SILVER) cleanly!
        if (custom_palette != nullptr && is_shadow == 0u) {
            custom_palette->apply_host_palette(bus, dst_pal0, cid, team, bright, live_pal);
        }

        int cx = 0;
        int cy = 0;
        u32 p_off = pos_ptr + 2u;
        for (int i = 0; i < cnt; ++i) {
            const u32 ent = spr + 10u + static_cast<u32>(i) * 4u;
            const u32 code = bank_code_base + static_cast<u32>(bus.read16(ent));
            const u8 sz = bus.read8(ent + 2u);
            const u8 attr = bus.read8(ent + 3u);
            const u8 pal_rel = (attr & 0x01u);
            const bool eff_flip_x = flip_x ^ ((attr & 0x20u) != 0u);
            const bool eff_flip_y = ((attr & 0x40u) != 0u);
            const u8 pal_out = static_cast<u8>(dst_pal0 + pal_rel);
            const int nx = static_cast<int>(sz & 0x0Fu) + 1;
            const int ny = static_cast<int>((sz >> 4u) & 0x0Fu) + 1;

            int dx = 0;
            int dy = 0;
            if (pos_hdr == 0u || i == 0) {
                dx = static_cast<int>(static_cast<i16>(bus.read16(p_off)));
                dy = static_cast<int>(static_cast<i16>(bus.read16(p_off + 2u)));
                p_off += 4u;
            } else {
                dx = static_cast<int>(static_cast<i8>(bus.read8(p_off)));
                dy = static_cast<int>(static_cast<i8>(bus.read8(p_off + 1u)));
                p_off += 2u;
            }
            cx += dx;
            cy += dy;

            const int base_x = flip_x ? (foot_x - cx - nx * 16) : (foot_x + cx);
            const int base_y = foot_y + cy;
            for (int ty = 0; ty < ny; ++ty) {
                const int sy = base_y + ty * 16;
                if (sy >= height || sy + 16 <= 0) continue;
                const int trow = eff_flip_y ? (ny - 1 - ty) : ty;
                for (int tx = 0; tx < nx; ++tx) {
                    const int sx = base_x + tx * 16;
                    if (sx >= width || sx + 16 <= 0) continue;
                    const int tcol = eff_flip_x ? (nx - 1 - tx) : tx;
                    const u32 tcode = (code & ~0x0Fu) + ((code + static_cast<u32>(tcol)) & 0x0Fu) +
                                      static_cast<u32>(trow) * 0x10u;
                    for (int py = 0; py < 16; ++py) {
                        const int dy_px = sy + py;
                        if (dy_px < min_y || dy_px >= height) continue;
                        const int src_y = eff_flip_y ? (15 - py) : py;
                        const std::size_t row_off = static_cast<std::size_t>(dy_px) * static_cast<std::size_t>(width);
                        for (int px = 0; px < 16; ++px) {
                            const int dx_px = sx + px;
                            if (dx_px < 0 || dx_px >= width) continue;
                            const int src_x = eff_flip_x ? (15 - px) : px;
                            const u8 cidx = sample_tile_px(tcode, src_x, src_y);
                            if (cidx == 15u) continue;
                            const std::size_t pidx = row_off + static_cast<std::size_t>(dx_px);
                            const u8 ep = static_cast<u8>((fb[pidx] >> 8u) & 0xFFu);
                            const u8 ec = static_cast<u8>(fb[pidx] & 0x0Fu);
                            if (ec != 15u) {
                                if (protect_select_cursor && ep == 27u) continue;
                                if (dy_px >= 206 && ep <= 3u) continue;
                            }
                            fb[pidx] = static_cast<u16>((static_cast<u16>(pal_out) << 8u) | cidx);
                        }
                    }
                }
            }
        }
        return true;
    };

    // ------------------------------------------------------------------------
    // Character Select 3-Slot Visual Team Strip (Option 1 — MvC2 style!):
    // Renders 3 crisp ROM portrait cards (36x24 each, y=14..37) in the upper
    // P1/P2 panels showing Pick 1, Pick 2, and Pick 3 side-by-side without
    // colliding with the central 16-character grid or SecretRoster (pal 248..251).
    // ------------------------------------------------------------------------
    if (state_.in_char_select != 0u) {
        // --------------------------------------------------------------------
        // 3-Fighter Standing Echelon Preview (P1 Left / P2 Right):
        // Capcom's 2v2 Character Select only renders 2 standing fighters (Pal 12 + Pal 13/14
        // for P1; Pal 15 + Pal 16/17 for P2). We snapshot Pick #2's native OBJ sprites +
        // live palette (including Custom Colors & Shadow) at pick3_stage == 1, and Pick #3's
        // during pick3_stage == 2, then composite the missing 3rd standing fighter cleanly
        // into unused high live_pal slots 232..235 without ever occluding the 4x5 Select Grid!
        // --------------------------------------------------------------------
        {
            constexpr u8 kPalSavedStandingBase = 232u; // 232..233 = P1, 234..235 = P2
            const auto obj = bus.active_obj_ram();
            const auto& ppu = bus.ppu();
            const int obj_xoffs_reg = static_cast<int>(ppu.obj_x_offset() & 0x3FFu);
            const int obj_yoffs_reg = static_cast<int>(ppu.obj_y_offset() & 0x3FFu);
            const int xoffs = 64 - obj_xoffs_reg;
            const int yoffs = 16 - obj_yoffs_reg;
            const int origin_x = 256 - (width / 2);
            const int origin_y = 16;

            auto read_obj_be16 = [&](std::size_t off) noexcept -> u16 {
                return static_cast<u16>((static_cast<u16>(obj[off]) << 8u) | obj[off + 1u]);
            };

            std::size_t last_obj = 0u;
            const std::size_t max_obj = obj.size() / 8u;
            for (std::size_t i = 0u; i < max_obj; ++i) {
                const u16 yw = read_obj_be16(i * 8u + 2u);
                const u16 aw = read_obj_be16(i * 8u + 6u);
                if (yw >= 0x8000u || aw >= 0xFF00u) break;
                last_obj = i + 1u;
            }

            auto capture_partner_standing = [&](int p, u16 c0, u16 target_cid, SelectStandingSnap& dst) noexcept {
                const u8 pal_base = static_cast<u8>((p == 0 ? 12u : 15u) + ((c0 == 0x0000u) ? 2u : 1u));
                const bool has_claws_pal = (target_cid == 0x0000u && c0 != 0x0000u);
                SelectStandingSnap tmp{};
                tmp.char_id = target_cid;
                for (std::size_t i = 0u; i < last_obj && tmp.sprite_count < tmp.sprites.size(); ++i) {
                    const std::size_t off = i * 8u;
                    const u16 xw = read_obj_be16(off + 0u);
                    const u16 yw = read_obj_be16(off + 2u);
                    const u16 cw = read_obj_be16(off + 4u);
                    const u16 aw = read_obj_be16(off + 6u);
                    if (xw == 0u && yw == 0u && cw == 0u && aw == 0u) continue;
                    const u8 pal = static_cast<u8>(aw & 0x001Fu);
                    if (pal != pal_base && !(has_claws_pal && pal == static_cast<u8>(pal_base + 1u))) continue;

                    int bx = static_cast<int>(xw & 0x3FFu);
                    int by = static_cast<int>(yw & 0x3FFu);
                    if ((aw & 0x0080u) != 0u) {
                        bx += obj_xoffs_reg;
                        by += obj_yoffs_reg;
                    }
                    bx = (bx + xoffs) & 0x3FF;
                    by = (by + yoffs) & 0x3FF;
                    if (bx >= 0x300) bx -= 0x400;
                    if (by >= 0x300) by -= 0x400;
                    const int sx = bx - origin_x;
                    const int sy = by - origin_y;
                    // Side guard so we only capture this player's standing sprite
                    if (p == 0 && sx > ox + 210) continue;
                    if (p == 1 && sx < ox + 174) continue;

                    auto& sp = tmp.sprites[tmp.sprite_count++];
                    sp.x = static_cast<i16>(sx);
                    sp.y = static_cast<i16>(sy);
                    sp.code = static_cast<u32>(cw) | ((static_cast<u32>(yw) & 0x6000u) << 3u);
                    sp.nx = static_cast<u8>(((aw >> 8u) & 0x0Fu) + 1u);
                    sp.ny = static_cast<u8>(((aw >> 12u) & 0x0Fu) + 1u);
                    sp.flip_x = ((aw & 0x0020u) != 0u) ? 1u : 0u;
                    sp.flip_y = ((aw & 0x0040u) != 0u) ? 1u : 0u;
                    sp.pal_rel = (pal == pal_base) ? 0u : 1u;
                }
                if (tmp.sprite_count > 0u) {
                    for (u32 c = 0u; c < 16u; ++c) {
                        tmp.pals[0][c] = live_pal[static_cast<std::size_t>(pal_base) * 16u + c];
                        tmp.pals[1][c] = live_pal[static_cast<std::size_t>(pal_base + 1u) * 16u + c];
                    }
                    tmp.valid = true;
                    dst = tmp;
                }
            };

            auto is_protected_select_pixel = [&](u16 existing_packed, int y, u8 front_pal, bool front_has_claws, bool behind_front) noexcept -> bool {
                const u8 ep = static_cast<u8>((existing_packed >> 8u) & 0xFFu);
                const u8 ec = static_cast<u8>(existing_packed & 0x0Fu);
                if (ec == 15u) return false;
                // Keep 1P/2P cursor badges (pal 27) and bottom fighter nameplates readable on top,
                // while letting our 3rd standing fighter stand IN FRONT of the 4x5 grid just like Pick #1 & Pick #3!
                if (ep == 27u) return true;
                if (y >= 206 && ep <= 3u) return true;
                // When drawing Pick #2 behind live Pick #3, let Pick #3's foreground pixels win!
                if (behind_front && (ep == front_pal || (front_has_claws && ep == static_cast<u8>(front_pal + 1u)))) {
                    return true;
                }
                return false;
            };

            auto draw_standing_snap = [&](int p, const SelectStandingSnap& snap, const TeamMember& member,
                                          bool refresh_confirmed_pal, int dx_off, int dy_off,
                                          u8 front_pal, bool front_has_claws, bool behind_front) noexcept {
                if (!snap.valid || snap.sprite_count == 0u) return;
                const u8 dst_pal0 = static_cast<u8>(kPalSavedStandingBase + static_cast<u8>(p * 2));
                const u16 cid = member.char_id;
                const u32 pal_rom = (refresh_confirmed_pal && cid <= 0x0024u && (cid & 1u) == 0u)
                    ? (bus.read32(kRomTblPalettes + static_cast<u32>(cid) * 2u) +
                       (member.alt_color != 0u ? 0x60u : 0u))
                    : 0u;
                if (pal_rom >= 0x00010000u && pal_rom + 0x40u < 0x00380000u) {
                    for (u32 subp = 0u; subp < 2u; ++subp) {
                        for (u32 c = 0u; c < 16u; ++c) {
                            if (c == 15u) {
                                live_pal[static_cast<std::size_t>(dst_pal0 + subp) * 16u + c] = Rgba8{0, 0, 0, 0};
                                continue;
                            }
                            const u16 w = bus.read16(pal_rom + (subp * 16u + c) * 2u);
                            Rgba8 col = decode_cps2_color(static_cast<u16>(0xF000u | (w & 0x0FFFu)), false);
                            if (member.is_shadow != 0u) {
                                const int lum = (static_cast<int>(col.r) * 77 + static_cast<int>(col.g) * 150 +
                                                 static_cast<int>(col.b) * 29) >> 8;
                                col = Rgba8{static_cast<u8>(lum / 6), static_cast<u8>(lum / 5),
                                            static_cast<u8>(std::min(255, (lum * 2) / 5 + 8)), 255u};
                            }
                            live_pal[static_cast<std::size_t>(dst_pal0 + subp) * 16u + c] = col;
                        }
                    }
                    if (custom_palette != nullptr && member.is_shadow == 0u) {
                        custom_palette->apply_host_palette(bus, dst_pal0, cid, p, 0x0Fu, live_pal);
                    }
                } else {
                    for (u32 c = 0u; c < 16u; ++c) {
                        live_pal[static_cast<std::size_t>(dst_pal0) * 16u + c]      = snap.pals[0][c];
                        live_pal[static_cast<std::size_t>(dst_pal0 + 1u) * 16u + c] = snap.pals[1][c];
                    }
                }
                // Iterate forward so later sprites in the captured list win over earlier ones (matching CPS-2 OBJ order)
                for (u8 si = 0u; si < snap.sprite_count; ++si) {
                    const auto& sp = snap.sprites[si];
                    const u8 pal_out = static_cast<u8>(dst_pal0 + sp.pal_rel);
                    for (int ty = 0; ty < static_cast<int>(sp.ny); ++ty) {
                        const int sy = static_cast<int>(sp.y) + dy_off + ty * 16;
                        if (sy >= height || sy + 16 <= 0) continue;
                        const int trow = sp.flip_y ? (static_cast<int>(sp.ny) - 1 - ty) : ty;
                        for (int tx = 0; tx < static_cast<int>(sp.nx); ++tx) {
                            const int sx = static_cast<int>(sp.x) + dx_off + tx * 16;
                            if (sx >= width || sx + 16 <= 0) continue;
                            const int tcol = sp.flip_x ? (static_cast<int>(sp.nx) - 1 - tx) : tx;
                            const u32 tcode = (sp.code & ~0x0Fu) + ((sp.code + static_cast<u32>(tcol)) & 0x0Fu) +
                                              static_cast<u32>(trow) * 0x10u;
                            for (int py = 0; py < 16; ++py) {
                                const int dy = sy + py;
                                if (dy < 24 || dy >= height) continue; // Keep top 3-card strip clear
                                const int src_y = sp.flip_y ? (15 - py) : py;
                                const std::size_t row_off = static_cast<std::size_t>(dy) * static_cast<std::size_t>(width);
                                for (int px = 0; px < 16; ++px) {
                                    const int dx = sx + px;
                                    if (dx < 0 || dx >= width) continue;
                                    const int src_x = sp.flip_x ? (15 - px) : px;
                                    const u8 cidx = sample_tile_px(tcode, src_x, src_y);
                                    if (cidx == 15u) continue;
                                    const std::size_t pidx = row_off + static_cast<std::size_t>(dx);
                                    if (is_protected_select_pixel(fb[pidx], dy, front_pal, front_has_claws, behind_front)) {
                                        continue;
                                    }
                                    fb[pidx] = static_cast<u16>((static_cast<u16>(pal_out) << 8u) | cidx);
                                }
                            }
                        }
                    }
                }
            };

            for (int p = 0; p < 2; ++p) {
                const u8 pbit = static_cast<u8>(1u << p);
                if ((active_players & pbit) == 0u) continue;
                const std::size_t pi = static_cast<std::size_t>(p);
                const auto& tm = state_.teams[pi];
                const u16 c0 = bus.read16(kAddrPointBase[pi] + kOffCharId2);
                const u16 c_partner = bus.read16(kAddrPartnerBase[pi] + kOffCharId2);
                const u8 pal_partner = static_cast<u8>((p == 0 ? 12u : 15u) + ((c0 == 0x0000u) ? 2u : 1u));

                if (tm.pick3_stage == 1u) {
                    select_pick3_anim_tick_[pi] = 0u;
                    // Pick #2 just confirmed -> capture its live standing pose & custom color!
                    capture_partner_standing(p, c0, tm.members[1].char_id, pick2_snap_[pi]);
                } else if (tm.pick3_stage == 2u) {
                    select_pick3_anim_tick_[pi] = 0u;
                    // Actively picking Pick #3: capture live Pick #3 continuously for fallback,
                    // and composite saved Pick #2 in mid-echelon behind Pick #3 & the 4x5 grid!
                    if (c_partner <= 0x0024u && (c_partner & 1u) == 0u) {
                        capture_partner_standing(p, c0, c_partner, pick3_snap_[pi]);
                    }
                    const bool f3_claws = (c_partner == 0x0000u && c0 != 0x0000u);
                    draw_standing_snap(p, pick2_snap_[pi], tm.members[1], false, (p == 0 ? +22 : -22), -28, pal_partner, f3_claws, true);
                } else if (tm.pick3_stage == 3u) {
                    // All 3 picked (Capcom restored Pick #2 to HW slot): play Pick #3's authentic
                    // Capcom Bank 0x32, Seq 0x06 confirmation presentation pose with exact confirmed
                    // Kick/Alt, Shadow, or Custom (C3..C6) colors!
                    if (select_pick3_anim_tick_[pi] < 60000u) ++select_pick3_anim_tick_[pi];
                    const u8 dst_pal0 = static_cast<u8>(kPalSavedStandingBase + static_cast<u8>(p * 2));
                    const int foot_x = (p == 0) ? (ox + 50) : (ox + kCps2NativeWidth - 50);
                    const int foot_y = 210;
                    const bool drew_pose = draw_rom_presentation_pose(
                        p, tm.members[2].char_id, tm.members[2].alt_color, tm.members[2].is_shadow,
                        foot_x, foot_y, (p == 1), 0x0Fu, select_pick3_anim_tick_[pi], dst_pal0, 24, true);
                    if (!drew_pose) {
                        draw_standing_snap(p, pick3_snap_[pi], tm.members[2], true, (p == 0 ? +10 : -10), +4, pal_partner, false, false);
                    }
                } else {
                    select_pick3_anim_tick_[pi] = 0u;
                }
            }
        }

        constexpr u8 kPalSelectFrame = 246u;
        constexpr std::array<Rgba8, 8> kSelectFramePal = {{
            Rgba8{ 17, 102, 255, 255}, // 0: Capcom royal-blue portrait backdrop
            Rgba8{ 16,  30,  68, 255}, // 1: Dark navy empty slot backdrop
            Rgba8{  0,   0,   0, 255}, // 2: Crisp black outer outline / shadow
            Rgba8{ 72, 224, 255, 255}, // 3: Locked pick cyan border
            Rgba8{255, 216,  56, 255}, // 4: Active Pick #3 gold border
            Rgba8{118, 255, 176, 255}, // 5: 3v3 Team Ready green border
            Rgba8{255, 255, 255, 255}, // 6: Bright white slot number / '?'
            Rgba8{ 48,  84, 152, 255}  // 7: Subtle blue idle slot border
        }};
        for (std::size_t i = 0u; i < kSelectFramePal.size(); ++i) {
            live_pal[static_cast<std::size_t>(kPalSelectFrame) * 16u + i] = kSelectFramePal[i];
        }

        constexpr int kCardW    = 36;
        constexpr int kCardH    = 22;
        constexpr int kCardStep = 38;
        constexpr int kCardY    = 2;

        // Iconic Capcom XMVSF lightning-slash trapezoid geometry (matching Battle HUD boxchar2.png!)
        auto slash_span = [&](int iy, int& out_l, int& out_r) noexcept {
            // Slanted parallelogram with classic mid-height lightning step (iy == 10)
            const int l_off = (iy < 10) ? (4 - iy / 2) : (2 - (iy - 10) / 3);
            const int r_off = (iy < 10) ? (iy / 2)     : (2 + (iy - 10) / 2);
            out_l = std::max(0, l_off);
            out_r = std::min(kCardW - 1, (kCardW - 1) - r_off);
        };

        for (int p = 0; p < 2; ++p) {
            const u8 pbit = static_cast<u8>(1u << p);
            if ((active_players & pbit) == 0u) continue;

            const auto& tm = state_.teams[static_cast<std::size_t>(p)];
            const u32 cur_base = kAddrCursorBase[static_cast<std::size_t>(p)];
            const u8 locked_count = bus.read8(cur_base + 0x03u);

            const int strip_x0 = (p == 0) ? (ox + 2) : (ox + kCps2NativeWidth - (kCardStep * 2 + kCardW) - 2);

            for (int slot = 0; slot < 3; ++slot) {
                bool filled = false;
                TeamMember slot_mem{};
                if (slot == 0) {
                    if (tm.pick3_stage >= 1u) {
                        filled = true;
                        slot_mem = tm.members[0];
                    } else if (locked_count >= 1u) {
                        filled = true;
                        slot_mem.char_id = bus.read16(kAddrPointBase[static_cast<std::size_t>(p)] + kOffCharId2);
                        slot_mem.alt_color = bus.read8(kAddrPointBase[static_cast<std::size_t>(p)] + kOffAltColor);
                    }
                } else if (slot == 1) {
                    if (tm.pick3_stage >= 1u) {
                        filled = true;
                        slot_mem = tm.members[1];
                    }
                } else {
                    if (tm.pick3_stage >= 3u) {
                        filled = true;
                        slot_mem = tm.members[2];
                    } else if (tm.pick3_stage == 2u) {
                        // Live portrait preview of the currently hovered 3rd fighter inside Card #3!
                        const u16 hov3 = bus.read16(kAddrPartnerBase[static_cast<std::size_t>(p)] + kOffCharId2);
                        if (hov3 <= 0x0024u && (hov3 & 1u) == 0u) {
                            filled = true;
                            slot_mem.char_id = hov3;
                            slot_mem.alt_color = bus.read8(kAddrPartnerBase[static_cast<std::size_t>(p)] + kOffAltColor);
                        }
                    }
                }

                const int cx0 = strip_x0 + slot * kCardStep;
                const u8 bg_c = filled ? 0u : 1u;
                u8 brd_c = 7u;
                if (tm.pick3_stage >= 3u) {
                    brd_c = 5u; // All 3 locked -> green!
                } else if (slot == 2 && tm.pick3_stage == 2u) {
                    brd_c = 4u; // Active Pick #3 prompt -> gold!
                } else if (filled) {
                    brd_c = 3u; // Locked pick -> cyan!
                }

                // Fill Capcom lightning-slash polygon with royal-blue backdrop + crisp 2px black drop-shadow
                for (int iy = 0; iy < kCardH; ++iy) {
                    int lx = 0, rx = 0;
                    slash_span(iy, lx, rx);
                    const int xl = (p == 0) ? lx : (kCardW - 1 - rx);
                    const int xr = (p == 0) ? rx : (kCardW - 1 - lx);
                    const int y  = kCardY + iy;
                    const bool top_bot = (iy == 0 || iy == kCardH - 1);

                    // Outer black outline & 2px diagonal drop-shadow on leading slash edge
                    put_fb_raw(cx0 + xl - 1, y, kPalSelectFrame, 2u);
                    put_fb_raw(cx0 + xr + 1, y, kPalSelectFrame, 2u);
                    put_fb_raw(cx0 + xr + 2, y, kPalSelectFrame, 2u);

                    for (int x = xl; x <= xr; ++x) {
                        const bool is_edge = top_bot || (x == xl) || (x == xr);
                        put_fb_raw(cx0 + x, y, kPalSelectFrame, is_edge ? brd_c : bg_c);
                    }
                }
                // Crisp 1px black bottom shadow under the lightning polygon
                {
                    int lx = 0, rx = 0;
                    slash_span(kCardH - 1, lx, rx);
                    const int xl = (p == 0) ? lx : (kCardW - 1 - rx);
                    const int xr = (p == 0) ? rx : (kCardW - 1 - lx);
                    for (int x = xl; x <= xr + 1; ++x) {
                        put_fb_raw(cx0 + x, kCardY + kCardH, kPalSelectFrame, 2u);
                    }
                }

                if (filled && slot_mem.char_id <= 0x0024u && (slot_mem.char_id & 1u) == 0u) {
                    const u8 port_pal = static_cast<u8>(kPalPortBase + static_cast<u8>(p * 3 + slot)); // 240..245
                    load_portrait_pal(slot_mem, port_pal, false);

                    std::array<u32, 3> col_tiles = {0u, 0u, 0u};
                    const u32 tbl_addr = kRomTblHudPortraits + (static_cast<u32>(slot_mem.char_id) << 3u);
                    for (u32 col = 0u; col < 3u; ++col) {
                        col_tiles[col] = kHudPortTileBase + static_cast<u32>(bus.read16(tbl_addr + col * 2u));
                    }

                    // Blit 48x32 ROM portrait clipped cleanly inside the lightning-slash polygon!
                    constexpr int kInH = kCardH - 2; // 20px
                    for (int fy = 0; fy < kInH; ++fy) {
                        const int iy = fy + 1;
                        int lx = 0, rx = 0;
                        slash_span(iy, lx, rx);
                        const int xl = ((p == 0) ? lx : (kCardW - 1 - rx)) + 1;
                        const int xr = ((p == 0) ? rx : (kCardW - 1 - lx)) - 1;
                        const int sy = std::min(31, 2 + (fy * 28) / kInH);
                        const u32 row = static_cast<u32>(sy >> 4);
                        for (int x = xl; x <= xr; ++x) {
                            const int sx_raw = std::min(47, 2 + (x * 44) / kCardW);
                            const int sx = (p == 0) ? sx_raw : (47 - sx_raw);
                            const u32 col = static_cast<u32>(sx >> 4);
                            const u32 base = col_tiles[col];
                            if (base == 0u) continue;
                            const u8 cidx = sample_tile_px(base + row * 0x10u, sx & 15, sy & 15);
                            if (cidx != 15u) {
                                put_fb_raw(cx0 + x, kCardY + iy, port_pal, cidx);
                            }
                        }
                    }
                }
            }
        }
        return;
    }

    // ------------------------------------------------------------------------
    // Stage Presentation Map (1P Arcade / 2P Versus, mode=4, sub=2, loop=2):
    // Render the 3rd fighter on BOTH sides playing Capcom's authentic animated
    // presentation pose (Bank 0x32, Seq 0x06 — verified recomp_part_31.cpp 04B49A)
    // with exact custom C3..C6 / Shadow / P1/P2 colors & live CRAM fade sync!
    // ------------------------------------------------------------------------
    if (in_stage_map) {
        constexpr u8 kPalStageMapBase = 232u; // 232..233 = P1 3rd, 234..235 = P2 3rd
        const auto vram = bus.vram();
        const u32 pal_vram_base = bus.ppu().palette_vram_offset();

        // Check whether Capcom's native standing fighter objects ($24==0x44, $26==0) for each side
        // are already visible ($1 != 0) so P2's 3rd fighter never appears prematurely before P2 #1 & #2!
        std::array<bool, 2> side_ready = {true, false};
        {
            bool p2_f0_vis = false;
            bool p2_f1_vis = false;
            u32 node = bus.read32(0x00FFDF00u);
            for (int guard = 0; guard < 64 && node >= 0x00FF4000u && node < 0x00FFFF00u; ++guard) {
                if (bus.read16(node + 0x24u) == 0x0044u &&
                    bus.read8(node + 0x26u) == 0x00u &&
                    bus.read8(node + 0x02u) == 1u &&
                    bus.read8(node + 0x01u) != 0u) {
                    if (bus.read8(node + 0x27u) == 0u) p2_f0_vis = true;
                    else p2_f1_vis = true;
                }
                node = bus.read32(node + 0x2Cu);
            }
            side_ready[1] = (p2_f0_vis && p2_f1_vis);
        }

        auto probe_pal_bright = [&](u32 obj_pal) noexcept -> u8 {
            u8 max_b = 0u;
            bool any_nz = false;
            for (u32 c = 0u; c < 15u; ++c) {
                const u32 voff = pal_vram_base + (obj_pal * 16u + c) * 2u;
                if (voff + 1u >= vram.size()) continue;
                const u16 w = static_cast<u16>((static_cast<u16>(vram[voff]) << 8u) | vram[voff + 1u]);
                if (w != 0u) {
                    any_nz = true;
                    const u8 b = static_cast<u8>((w >> 12u) & 0x0Fu);
                    if (b > max_b) max_b = b;
                }
            }
            return any_nz ? max_b : 0x0Fu;
        };

        const u16 p1_hw0 = bus.read16(kAddrPointBase[0] + kOffCharId2);
        const u16 p1_hw1 = bus.read16(kAddrPartnerBase[0] + kOffCharId2);
        u16 p1_c2_resolved = pick_distinct_fallback_char(p1_hw0, p1_hw1, 0);
        for (int t = 0; t < 2; ++t) {
            const std::size_t ti = static_cast<std::size_t>(t);
            if (!side_ready[ti]) {
                stage_map_anim_tick_[ti] = 0u;
                continue;
            }
            if (stage_map_anim_tick_[ti] < 60000u) ++stage_map_anim_tick_[ti];
            const auto& tm = state_.teams[ti];
            const u16 hw_c0 = bus.read16(kAddrPointBase[ti] + kOffCharId2);
            const u16 hw_c1 = bus.read16(kAddrPartnerBase[ti] + kOffCharId2);
            const u8 bright = probe_pal_bright(t == 0 ? 12u : 15u);

            // Resolve 3rd fighter identically to VS screen & Battle
            u16 c2 = pick_distinct_fallback_char(hw_c0, hw_c1, t);
            u8 alt2 = 0u;
            u8 shd2 = 0u;
            bool human_picked = false;
            if (tm.pick3_stage == 3u) {
                static constexpr std::array<std::size_t, 3> kSearchOrder = {2u, 1u, 0u};
                for (const std::size_t idx : kSearchOrder) {
                    const auto& cand = tm.members[idx];
                    if (cand.initialized != 0u && cand.char_id != hw_c0 && cand.char_id != hw_c1) {
                        c2 = cand.char_id;
                        alt2 = cand.alt_color;
                        shd2 = cand.is_shadow;
                        human_picked = true;
                        break;
                    }
                }
            }
            if (t == 0) {
                p1_c2_resolved = c2;
            } else if (!human_picked) {
                // CPU 3rd fighter uses authentic P1 color unless mirror-matching P1's team!
                alt2 = (c2 == p1_hw0 || c2 == p1_hw1 || c2 == p1_c2_resolved) ? 1u : 0u;
            }

            const u8 dst_pal0 = static_cast<u8>(kPalStageMapBase + static_cast<u8>(t * 2));
            const int foot_x = (t == 0) ? (ox + 96) : (ox + kCps2NativeWidth - 68);
            const int foot_y = 206;
            draw_rom_presentation_pose(t, c2, alt2, shd2, foot_x, foot_y, (t == 1), bright,
                                       stage_map_anim_tick_[ti], dst_pal0, 20, false);
        }
        return;
    }

    // ------------------------------------------------------------------------
    // Authentic Single-Bar 3-Character Giant Super Flash Cut-In (y=32..95, 64px):
    // Replaces Capcom's single-character portrait inside the exact same y=32..95
    // fiery orange bar with ALL 2 or 3 participating fighters' REAL 64px Giant
    // Super Portraits from ROM (table 0x000FB396, 3-palette banks 0x0011A27C/
    // 0x0011AE9C), arranged Front (Point) -> Middle (A1) -> Back (A2) in ONE bar!
    // Uses live_pal[240..248] (3 palettes x 3 chars) + live_pal[249] (orange bar),
    // with ZERO CPS-2 CRAM collision.
    // ------------------------------------------------------------------------
    const bool super_freeze_live = (bus.read8(0x00FF500Au) != 0u);
    auto is_native_var_combo_flash = [&](int t) noexcept -> bool {
        const u32 pbase = kAddrPointBase[static_cast<std::size_t>(t)];
        return (bus.read8(pbase + kOffSpecialFlag) == 0x08u) &&
               (bus.read8(pbase + 0x0257u) != 0u);
    };
    auto team_can_show_cutin = [&](int t) noexcept -> bool {
        const auto& tm = state_.teams[static_cast<std::size_t>(t)];
        if (tm.team_hyper_active != 0u && tm.team_hyper_flash_timer != 0u && tm.team_hyper_participants >= 2u) {
            // Never override the opponent's solo Super portrait if the opponent owns the Super Freeze!
            const bool opp_flash = (bus.read8(kAddrPointBase[static_cast<std::size_t>(1 - t)] + 0x0257u) != 0u);
            const bool own_flash = (bus.read8(kAddrPointBase[static_cast<std::size_t>(t)] + 0x0257u) != 0u);
            return own_flash || !opp_flash;
        }
        // Also display the 2-character orange-bar cut-in for Capcom's native Variable Combination
        // (QCF + HP+HK -> $259 == 0x08 -> sub_011470 28-frame freeze, which had no portrait in 1996 XMVSF)!
        return is_native_var_combo_flash(t);
    };
    const int flash_team = (super_freeze_live && team_can_show_cutin(0)) ? 0
                         : ((super_freeze_live && team_can_show_cutin(1)) ? 1 : -1);
    if (flash_team >= 0) {
        const auto& tm = state_.teams[static_cast<std::size_t>(flash_team)];
        const bool is_team_hyper_flash = (tm.team_hyper_active != 0u && tm.team_hyper_flash_timer != 0u && tm.team_hyper_participants >= 2u);
        int elapsed = 0;
        if (is_team_hyper_flash) {
            const int timer = static_cast<int>(tm.team_hyper_flash_timer);
            elapsed = std::max(0, static_cast<int>(kTeamHyperFlashFrames) - timer);
        } else {
            // Native Variable Combination (sub_011470, 28-frame freeze tracked in 0xFF53EA)
            const int rem = static_cast<int>(bus.read16(0x00FF53EAu));
            elapsed = (rem > 0 && rem <= 28) ? (28 - rem) : 28;
        }
        const int max_chars = (is_team_hyper_flash && tm.team_hyper_participants >= 3u) ? 3 : 2;
        const bool facing_right = (bus.read8(kAddrPointBase[static_cast<std::size_t>(flash_team)] + kOffFacing) != 0u);

        // Gather participating fighters FIRST; if fewer than 2 are alive, leave Capcom's native
        // single-character Super Portrait 100% untouched!
        std::array<u8, 3> order = {0xFFu, 0xFFu, 0xFFu};
        int count = 0;
        if (tm.point_index < 3u) {
            order[static_cast<std::size_t>(count++)] = tm.point_index;
        }
        if (!is_team_hyper_flash && tm.slot_member[1] < 3u && tm.slot_member[1] != tm.point_index) {
            const u8 p1_idx = tm.slot_member[1];
            if (tm.members[p1_idx].role != static_cast<u8>(FighterRoleState::Ko) && tm.members[p1_idx].green_hp > 0u) {
                order[static_cast<std::size_t>(count++)] = p1_idx;
            }
        }
        for (u8 k = 1u; k <= 2u && count < max_chars; ++k) {
            const u8 idx = static_cast<u8>((tm.point_index + k) % 3u);
            if (idx == order[0] || idx == order[1]) continue;
            if (tm.members[idx].role != static_cast<u8>(FighterRoleState::Ko) && tm.members[idx].green_hp > 0u) {
                order[static_cast<std::size_t>(count++)] = idx;
            }
        }
        if (count >= 2) {
        constexpr int kBarY = 32;
        constexpr int kBarH = 64;
        constexpr u8  kPalBarOrange = 249u;
        constexpr u32 kRomSuperPortAnim  = 0x000FB396u;
        constexpr u32 kRomSuperPortPalP1 = 0x0011A27Cu;
        constexpr u32 kRomSuperPortPalP2 = 0x0011AE9Cu;
        constexpr std::array<u16, 7> kCapcomOrangeWords = {
            0xFF60u, 0xFF70u, 0xFF80u, 0xFF90u, 0xFFA0u, 0xFFB0u, 0xFFC0u
        };

        // Load Capcom's authentic fiery orange-gold gradient into live_pal[249][0..6],
        // plus panel divider black [7] and bright gold highlight [8]
        for (std::size_t i = 0u; i < kCapcomOrangeWords.size(); ++i) {
            live_pal[static_cast<std::size_t>(kPalBarOrange) * 16u + i] =
                decode_cps2_color(kCapcomOrangeWords[i], false);
        }
        live_pal[static_cast<std::size_t>(kPalBarOrange) * 16u + 7u] = Rgba8{0, 0, 0, 255};
        live_pal[static_cast<std::size_t>(kPalBarOrange) * 16u + 8u] = Rgba8{255, 248, 168, 255};

        // Cleanly repaint Capcom's single y=32..95 orange bar so all 2/3 Giant Portraits compose cleanly
        for (int ry = 0; ry < kBarH; ++ry) {
            const int y = kBarY + ry;
            // Smooth top-to-bottom fiery orange -> bright yellow-gold horizontal bands (matching charbar.png)
            const int band = (ry * 7) / kBarH;
            const int stripe = ((ry >> 3) & 1) ? std::min(6, band + 1) : band;
            const u8 bg_c = static_cast<u8>(std::clamp(stripe, 0, 6));
            for (int x = 0; x < width; ++x) {
                put_fb_raw(x, y, kPalBarOrange, bg_c);
            }
        }

        // Helper to load a character's 3-palette Giant Super Portrait bank (48 colors) into live_pal[base..base+2]
        const auto load_super_port_pals = [&](const TeamMember& mem, u8 base_pal) noexcept {
            const u32 pal_tbl = (mem.alt_color != 0u) ? kRomSuperPortPalP2 : kRomSuperPortPalP1;
            const u32 char_off = (static_cast<u32>(mem.char_id) << 4u) * 5u;
            const bool has_rom = (mem.char_id <= 0x0024u && (mem.char_id & 1u) == 0u &&
                                  bus.read16(pal_tbl + char_off) != 0u);
            for (u32 p = 0u; p < 3u; ++p) {
                const std::size_t dst_off = static_cast<std::size_t>(base_pal + p) * 16u;
                for (u32 c = 0u; c < 16u; ++c) {
                    if (c == 15u) {
                        live_pal[dst_off + c] = Rgba8{0, 0, 0, 0};
                        continue;
                    }
                    Rgba8 col{};
                    if (has_rom) {
                        const u16 w = bus.read16(pal_tbl + char_off + (p * 16u + c) * 2u);
                        col = decode_cps2_color(static_cast<u16>(0xF000u | (w & 0x0FFFu)), false);
                    } else {
                        const u8 v = static_cast<u8>(32u + c * 14u);
                        col = Rgba8{v, v, v, 255u};
                    }
                    if (mem.is_shadow != 0u) {
                        const int lum = (static_cast<int>(col.r) * 77 + static_cast<int>(col.g) * 150 + static_cast<int>(col.b) * 29) >> 8;
                        if (col.r >= 210u && col.g >= 210u && col.b >= 190u) {
                            col = Rgba8{255, 224, 64, 255};
                        } else if (lum >= 150) {
                            col = Rgba8{static_cast<u8>(lum / 5), static_cast<u8>(lum / 4),
                                        static_cast<u8>(std::min(255, (lum * 3) / 5 + 16)), 255};
                        } else {
                            col = Rgba8{static_cast<u8>(lum / 7), static_cast<u8>(lum / 6),
                                        static_cast<u8>(std::min(255, lum / 3 + 8)), 255};
                        }
                    }
                    live_pal[dst_off + c] = col;
                }
            }
        };

        // Helper to draw a character's authentic Giant Super Portrait from ROM table 0x000FB396
        // at full 64px vertical height (y=32..95, filling top-to-bottom with zero flat cut-off!)
        // and 80% horizontal width, clipped cleanly to its own diagonal comic-book panel!
        // Because each panel aligns the character's FACE (front edge), excess capes/shoulders never
        // cover the neighboring teammates!
        constexpr int kSrcStride = 256;
        constexpr int kScaleNumX = 4; // 80% horizontal width -> all 3 faces fit cleanly in 128px panels
        constexpr int kScaleDenX = 5;
        constexpr int kDstH      = kBarH; // Full 64px vertical height (y=32..95, 1:1 vertical pixels!)
        constexpr int kDstTopY   = kBarY; // Touches exact top & bottom edges of Capcom's orange bar!

        const auto seam_slant = [&](int ry) noexcept -> int {
            // Subtle 16px comic-book diagonal slash across the 64px bar height
            const int d = (ry / 4) - 8; // -8..+7
            return facing_right ? -d : d;
        };

        const auto draw_giant_portrait_panel = [&](const TeamMember& mem, u8 base_pal,
                                                   int panel_base_l, int panel_base_r,
                                                   bool has_left_seam, bool has_right_seam,
                                                   int slide_dx, bool flip_x) noexcept {
            if (mem.char_id > 0x0024u || (mem.char_id & 1u) != 0u) return;
            const i16 rel = static_cast<i16>(bus.read16(kRomSuperPortAnim + mem.char_id));
            const u32 anim_addr = static_cast<u32>(static_cast<i32>(kRomSuperPortAnim) + static_cast<i32>(rel));
            const u32 spr_ptr = bus.read32(anim_addr + 4u);
            if (spr_ptr == 0u || spr_ptr >= 0x00380000u) return;

            const int cnt = std::min<int>(40, static_cast<int>(bus.read16(spr_ptr + 4u)) + 1);
            const u32 pos_ptr = bus.read32(spr_ptr + 6u);
            if (pos_ptr == 0u || pos_ptr >= 0x00380000u) return;
            const u16 pos_hdr = bus.read16(pos_ptr);

            // Pass 1: compute exact horizontal bounding box [min_x, max_x]
            int cx = 0;
            int cy = 0;
            int min_x = 9999;
            int max_x = -9999;
            u32 p_off = pos_ptr + 2u;
            for (int i = 0; i < cnt; ++i) {
                const u8 sz = bus.read8(spr_ptr + 10u + static_cast<u32>(i) * 4u + 2u);
                const int w = (static_cast<int>(sz & 0x0Fu) + 1) * 16;
                int dx = 0;
                int dy = 0;
                if (pos_hdr == 0u || i == 0) {
                    dx = static_cast<int>(static_cast<i16>(bus.read16(p_off)));
                    dy = static_cast<int>(static_cast<i16>(bus.read16(p_off + 2u)));
                    p_off += 4u;
                } else {
                    dx = static_cast<int>(static_cast<i8>(bus.read8(p_off)));
                    dy = static_cast<int>(static_cast<i8>(bus.read8(p_off + 1u)));
                    p_off += 2u;
                }
                cx += dx;
                cy += dy;
                min_x = std::min(min_x, cx);
                max_x = std::max(max_x, cx + w);
            }
            if (min_x >= max_x) return;
            const int port_w = std::min<int>(kSrcStride, max_x - min_x);

            // Pass 2: compose full-res portrait into local scratch buffer (0xFFFF = transparent)
            std::array<u16, static_cast<std::size_t>(kSrcStride * kBarH)> src_buf{};
            src_buf.fill(0xFFFFu);
            cx = 0;
            cy = 0;
            p_off = pos_ptr + 2u;
            for (int i = 0; i < cnt; ++i) {
                const u32 ent = spr_ptr + 10u + static_cast<u32>(i) * 4u;
                const u32 code = 0x10000u + static_cast<u32>(bus.read16(ent));
                const u8 sz = bus.read8(ent + 2u);
                const u8 pal_off = bus.read8(ent + 3u) & 0x03u;
                const int nx = static_cast<int>(sz & 0x0Fu) + 1;
                const int ny = static_cast<int>((sz >> 4u) & 0x0Fu) + 1;
                const u8 pal = static_cast<u8>(base_pal + (pal_off < 3u ? pal_off : 0u));
                const u16 pal_hi = static_cast<u16>(static_cast<u16>(pal) << 8u);

                int dx = 0;
                int dy = 0;
                if (pos_hdr == 0u || i == 0) {
                    dx = static_cast<int>(static_cast<i16>(bus.read16(p_off)));
                    dy = static_cast<int>(static_cast<i16>(bus.read16(p_off + 2u)));
                    p_off += 4u;
                } else {
                    dx = static_cast<int>(static_cast<i8>(bus.read8(p_off)));
                    dy = static_cast<int>(static_cast<i8>(bus.read8(p_off + 1u)));
                    p_off += 2u;
                }
                cx += dx;
                cy += dy;

                for (int ty = 0; ty < ny; ++ty) {
                    const int base_y = cy + ty * 16;
                    if (base_y >= kBarH || base_y + 16 <= 0) continue;
                    for (int tx = 0; tx < nx; ++tx) {
                        const u32 tile_code = (code & ~0x0Fu) + ((code + static_cast<u32>(tx)) & 0x0Fu) +
                                              static_cast<u32>(ty) * 0x10u;
                        for (int py = 0; py < 16; ++py) {
                            const int sy = base_y + py;
                            if (sy < 0 || sy >= kBarH) continue;
                            for (int px = 0; px < 16; ++px) {
                                const u8 cidx = sample_tile_px(tile_code, px, py);
                                if (cidx == 15u) continue;
                                const int sx = (cx - min_x) + tx * 16 + px;
                                if (sx >= 0 && sx < port_w) {
                                    src_buf[static_cast<std::size_t>(sy * kSrcStride + sx)] =
                                        static_cast<u16>(pal_hi | cidx);
                                }
                            }
                        }
                    }
                }
            }

            // Pass 3: crisp inverse-mapped 80% H x 100% V blit clipped to this diagonal comic panel!
            const int scaled_w = std::max(1, (port_w * kScaleNumX) / kScaleDenX);
            const int panel_w  = panel_base_r - panel_base_l;
            int draw_x0 = panel_base_l + (panel_w - scaled_w) / 2;
            if (scaled_w > panel_w) {
                // Keep the character's FACE (leading/front edge) 100% inside the panel; clip only trailing cape!
                draw_x0 = flip_x ? (panel_base_r - scaled_w - 4) : (panel_base_l + 4);
            }
            draw_x0 += slide_dx;

            for (int dy = 0; dy < kDstH; ++dy) {
                const int dst_y = kDstTopY + dy;
                const int ry    = dst_y - kBarY;
                const int slant = seam_slant(ry);
                const int clip_l = has_left_seam  ? (panel_base_l + slant) : panel_base_l;
                const int clip_r = has_right_seam ? (panel_base_r + slant) : panel_base_r;
                const std::size_t row_off = static_cast<std::size_t>(dy * kSrcStride);

                const int x_start = std::max(clip_l, draw_x0);
                const int x_end   = std::min(clip_r, draw_x0 + scaled_w);
                for (int dst_x = x_start; dst_x < x_end; ++dst_x) {
                    const int dx_local = dst_x - draw_x0;
                    int sx = std::min(port_w - 1, (dx_local * kScaleDenX) / kScaleNumX);
                    if (flip_x) sx = (port_w - 1) - sx;
                    const u16 px_val = src_buf[row_off + static_cast<std::size_t>(sx)];
                    if (px_val != 0xFFFFu) {
                        put_fb_raw(dst_x, dst_y, static_cast<u8>(px_val >> 8u), static_cast<u8>(px_val & 0xFFu));
                    }
                }
            }
        };

        // Render all 2 or 3 participating fighters into equal diagonal panels inside the SINGLE y=32..95 bar!
        // Point occupies the leading panel (Left when facing left, Right when facing right), with A1 & A2 behind!
        const int panel_w = kCps2NativeWidth / count; // 128px for 3 chars, 192px for 2 chars
        for (int s = count - 1; s >= 0; --s) {
            const int delay = s * 3; // Crisp 3-frame cascade: Point -> A1 -> A2
            if (elapsed < delay) continue;
            const int local_t = elapsed - delay;
            const int slide_rem = std::max(0, 6 - local_t);
            const int slide_px  = slide_rem * slide_rem * 2; // Smooth ease-out: 72 -> 50 -> 32 -> 18 -> 8 -> 2 -> 0
            const int slide_dx  = facing_right ? -slide_px : slide_px;

            // Visual panel index 0..count-1 from left to right
            const int visual_idx = facing_right ? (count - 1 - s) : s;
            const int pl = ox + visual_idx * panel_w;
            const int pr = (visual_idx == count - 1) ? (ox + kCps2NativeWidth) : (pl + panel_w);
            const bool has_l_seam = (visual_idx > 0);
            const bool has_r_seam = (visual_idx < count - 1);

            const u8 mi = order[static_cast<std::size_t>(s)];
            const auto& mem = tm.members[mi];
            const u8 base_pal = static_cast<u8>(kPalPortBase + static_cast<u8>(s * 3)); // 240, 243, 246
            load_super_port_pals(mem, base_pal);
            draw_giant_portrait_panel(mem, base_pal, pl, pr, has_l_seam, has_r_seam, slide_dx, facing_right);
        }

        // Crisp Capcom comic-book diagonal divider slashes between the panels (black + bright gold highlight)
        for (int seam_i = 1; seam_i < count; ++seam_i) {
            const int seam_x0 = ox + seam_i * panel_w;
            for (int ry = 0; ry < kBarH; ++ry) {
                const int y = kBarY + ry;
                const int sx = seam_x0 + seam_slant(ry);
                put_fb_raw(sx - 1, y, kPalBarOrange, 7u); // Crisp black border
                put_fb_raw(sx,     y, kPalBarOrange, 8u); // Bright gold-white slash
                put_fb_raw(sx + 1, y, kPalBarOrange, 7u); // Crisp black border
            }
        }
        return;
        }
    }

    // Auto-hide normal Battle HUD whenever Capcom hides it (Super Flash, KO banner, Intro, Victory)
    // or whenever both Point fighters are not actively spawned (Opening Intro / "COMBINE YOUR POWERS").
    if (bus.read16(0xFFFA9Cu) == 0u ||
        bus.read8(0x00FF500Au) != 0u ||
        bus.read8(kAddrPointBase[0] + kOffActive) == 0u ||
        bus.read8(kAddrPointBase[1] + kOffActive) == 0u) return;

    const auto draw_hud_name = [&](int x0, int y0, const char* text, bool is_ko) noexcept {
        int cx = x0;
        for (const char* p = text; *p != '\0'; ++p) {
            const auto& rows = glyph5(*p);
            for (int ry = 0; ry < 7; ++ry) {
                const u8 bits = rows[static_cast<std::size_t>(ry)];
                // Subtle Capcom-style italic slant (+1px right on top 3 rows)
                const int slant = (ry < 3) ? 1 : 0;
                const u8 fg = is_ko ? 14u : ((ry < 3) ? 4u : 3u);
                for (int rx = 0; rx < 5; ++rx) {
                    if ((bits & (0x10u >> rx)) != 0u) {
                        put_fb(cx + rx + slant + 1, y0 + ry + 1, kPalHudBar, 0u);
                        put_fb(cx + rx + slant,     y0 + ry,     kPalHudBar, fg);
                    }
                }
            }
            cx += 6;
        }
    };

    for (int t = 0; t < 2; ++t) {
        const auto& tm = state_.teams[static_cast<std::size_t>(t)];
        // Apocalypse (0x10) is a solo boss with its own bottom HP bar: skip 3v3 reserve HUD for that side!
        if (tm.members[tm.point_index].char_id == kCharApocalypse) continue;

        // Render ONLY Assist 2 (r = 1, the 3rd fighter) in Box #2 (y=39..56), directly aligned
        // with Assist 2's 3rd life bar (y=48..54) — Point & Assist 1 already share Capcom's
        // native top lightning box + bars 1 & 2, so no orphan 3rd box hangs below!
        {
            constexpr int r = 1;
            // Always show whichever member (0, 1, or 2) is NOT currently resident in Capcom's
            // two native HUD hardware slots (slot_member[0]=Point, slot_member[1]=Partner 1),
            // so native Tag-Ins never duplicate a fighter on Bar 3 while hiding the true 3rd member!
            u8 mi = static_cast<u8>((tm.point_index + 2u) % 3u);
            for (u8 cand = 0u; cand < 3u; ++cand) {
                if (cand != tm.slot_member[0] && cand != tm.slot_member[1]) {
                    mi = cand;
                    break;
                }
            }
            const auto& mem = tm.members[mi];
            const bool is_ko = (mem.role == static_cast<u8>(FighterRoleState::Ko) || mem.green_hp == 0u);
            const bool is_active_assist = (tm.active_assist_index == mi);
            const bool is_hold_tag = (tm.assist_hold_frames[static_cast<std::size_t>(r)] > 0u);

            const u8 port_pal = static_cast<u8>(kPalPortBase + static_cast<u8>(t * 2 + r));

            // 1. Load fighter's authentic Pal 0 from ROM (kRomTblPalettes) into live_pal[241 / 243]
            load_portrait_pal(mem, port_pal, is_ko);

            // 2. Render Capcom-style 45-degree Lightning-Slash ROM mini-portrait for Assist 2
            //    at y=39..56 (directly beside Assist 2's life bar at y=48..54!).
            constexpr int py = 39;
            constexpr int kPortH = 18;
            constexpr int kFaceW = 26;
            constexpr int kFaceH = 16;

            // Inner diagonal edge offset from outer screen edge for row iy (0..17):
            // 45-degree slant with a +3px comic lightning notch at iy == 8 (exact Point portrait motif!)
            const auto slash_width_for_row = [](int iy) noexcept -> int {
                return (iy < 8) ? (33 - iy) : (29 - (iy - 8));
            };

            const bool has_status_edge = is_active_assist || is_hold_tag || is_ko;
            const u8 status_edge_col = is_active_assist ? 11u : (is_hold_tag ? 12u : 14u);

            // Read the 3 column tile bases from 0x0073F6 + (char_id << 3)
            std::array<u32, 3> col_tiles = {0u, 0u, 0u};
            if (mem.char_id <= 0x0024u && (mem.char_id & 1u) == 0u) {
                const u32 tbl_addr = kRomTblHudPortraits + (static_cast<u32>(mem.char_id) << 3u);
                for (u32 col = 0u; col < 3u; ++col) {
                    col_tiles[col] = kHudPortTileBase + static_cast<u32>(bus.read16(tbl_addr + col * 2u));
                }
            }

            const auto sample_portrait_px = [&](int sx, int sy) noexcept -> u8 {
                if (sx < 0 || sx >= 48 || sy < 0 || sy >= 32) return 15u;
                const u32 col = static_cast<u32>(sx >> 4);
                const u32 row = static_cast<u32>(sy >> 4);
                const u32 base = col_tiles[col];
                if (base == 0u) return 15u;
                return sample_tile_px(base + row * 0x10u, sx & 15, sy & 15);
            };

            // Fill lightning-slash polygon flush with outer screen edge (x=0 for P1, x=width-1 for P2)
            // so Boxes 1, 2, and 3 stack cleanly along the same diagonal with zero gap behind in Widescreen!
            for (int iy = 0; iy < kPortH; ++iy) {
                const int w_row = slash_width_for_row(iy);
                const int y = py + iy;
                if (t == 0) {
                    for (int x = 0; x < w_row; ++x) {
                        put_fb(x, y, kPalHudBg, is_ko ? 1u : 0u);
                    }
                    if (has_status_edge) {
                        put_fb(w_row - 1, y, kPalHudBar, status_edge_col);
                    }
                    // 2px crisp black drop-shadow along the 45-degree lightning edge (matches Point portrait!)
                    put_fb(w_row,     y, kPalHudBar, 0u);
                    put_fb(w_row + 1, y, kPalHudBar, 0u);
                } else {
                    for (int x = 0; x < w_row; ++x) {
                        put_fb(width - 1 - x, y, kPalHudBg, is_ko ? 1u : 0u);
                    }
                    if (has_status_edge) {
                        put_fb(width - w_row, y, kPalHudBar, status_edge_col);
                    }
                    put_fb(width - 1 - w_row, y, kPalHudBar, 0u);
                    put_fb(width - 2 - w_row, y, kPalHudBar, 0u);
                }
            }
            // Crisp 1px black bottom shadow under the lightning polygon
            {
                const int w_bot = slash_width_for_row(kPortH - 1);
                const int yb = py + kPortH;
                for (int x = 0; x <= w_bot; ++x) {
                    const int dx = (t == 0) ? x : (width - 1 - x);
                    put_fb(dx, yb, kPalHudBar, 0u);
                }
            }

            // Blit high-detail 26x16 ROM portrait face (1.5:1 scale) clipped cleanly inside the lightning polygon
            for (int fy = 0; fy < kFaceH; ++fy) {
                const int iy = fy + 1;
                const int w_row = slash_width_for_row(iy);
                const int sy = 3 + (fy * 3) / 2;
                for (int fx = 0; fx < kFaceW; ++fx) {
                    const int local_x = fx; // Distance from outer screen edge
                    if (local_x >= w_row - (has_status_edge ? 1 : 0)) continue;
                    const int sx = 4 + (fx * 3) / 2;
                    u8 cidx = sample_portrait_px(sx, sy);
                    if (cidx == 15u) {
                        cidx = sample_portrait_px(sx + 1, sy);
                    }
                    if (cidx != 15u) {
                        const int dx = (t == 0) ? local_x : (width - 1 - local_x);
                        put_fb(dx, py + iy, port_pal, cidx);
                    }
                }
            }

            // 3. Render Capcom-styled 3rd Parallelogram Life Bar (6px) + Gray Ruler (2px) + Overlapping Name (A2)
            //    Spans cleanly from right next to Box #2's diagonal (x=34 / width-35) to the center timer (ox+174 / ox+209)
            //    in both 384x224 Native and 416x224 Widescreen!
            if (r == 1) {
                const int by = 48;
                constexpr int kBarH = 6;
                const int bar_span = (ox + 174) - 34 + 1; // 141px in 384x224, 157px in 416x224
                const int x_base = (t == 0) ? 34 : (ox + 209);

                const u16 clamped_green = std::min<u16>(mem.green_hp, kMaxHp);
                const u16 clamped_red   = std::min<u16>(std::max<u16>(mem.red_hp, clamped_green), kMaxHp);
                const int green_w = is_ko ? 0 : static_cast<int>((static_cast<u32>(clamped_green) * static_cast<u32>(bar_span)) / kMaxHp);
                const int red_w   = is_ko ? 0 : static_cast<int>((static_cast<u32>(clamped_red)   * static_cast<u32>(bar_span)) / kMaxHp);

                // 6px vibrant green/red parallelogram matching Capcom's native Bar #2 slant.
                // Empty/KO portion uses Capcom's segmented gray (#889088 + diagonal ticks) just like Bar #2!
                for (int dy = 0; dy < kBarH; ++dy) {
                    const int xl = (t == 0) ? (x_base - dy) : (x_base + dy);
                    const int xr = xl + bar_span - 1;
                    const u8 g_col = (dy == 0) ? 5u : ((dy == kBarH - 1) ? 7u : 6u);
                    const u8 r_col = (dy == 0) ? 8u : 9u;

                    put_fb(xl - 1, by + dy, kPalHudBar, 0u);
                    put_fb(xr + 1, by + dy, kPalHudBar, 0u);

                    for (int ix = 0; ix < bar_span; ++ix) {
                        // P1 fills right-to-left toward center timer; P2 fills left-to-right from center timer
                        const int dist = (t == 0) ? (bar_span - 1 - ix) : ix;
                        u8 cidx = ((ix % 16) == 0 && ix > 0) ? 2u : 10u; // Capcom segmented gray empty/KO track
                        if (dist < green_w) {
                            cidx = g_col;
                        } else if (dist < red_w) {
                            cidx = r_col;
                        }
                        put_fb(xl + ix, by + dy, kPalHudBar, cidx);
                    }
                }

                // 2px Capcom gray measurement ruler directly below Bar #3 (y = 54..55)
                for (int ry = 0; ry < 2; ++ry) {
                    const int dy = kBarH + ry;
                    const int xl = (t == 0) ? (x_base - dy) : (x_base + dy);
                    const int xr = xl + bar_span - 1;
                    put_fb(xl - 1, by + dy, kPalHudBar, 0u);
                    put_fb(xr + 1, by + dy, kPalHudBar, 0u);
                    for (int ix = 0; ix < bar_span; ++ix) {
                        const bool tick = (((ix + ry) % 16) == 0);
                        u8 cidx = tick ? 2u : 10u;
                        if (ry == 1 && is_active_assist) {
                            cidx = 11u;
                        }
                        put_fb(xl + ix, by + dy, kPalHudBar, cidx);
                    }
                }

                // Optional hold-tag (gold) or cooldown (amber) progress on bottom ruler row (y = 55)
                if (!is_ko && !is_active_assist) {
                    const int dy = kBarH + 1;
                    const int xl = (t == 0) ? (x_base - dy) : (x_base + dy);
                    const int xr = xl + bar_span - 1;
                    if (is_hold_tag) {
                        const int tag_w = static_cast<int>(
                            (static_cast<u32>(std::min<u8>(tm.assist_hold_frames[1], kHoldTagFrames)) * static_cast<u32>(bar_span)) /
                            kHoldTagFrames);
                        for (int ix = 0; ix < tag_w; ++ix) {
                            const int dx = (t == 0) ? (xr - ix) : (xl + ix);
                            put_fb(dx, by + dy, kPalHudBar, 12u);
                        }
                    } else if (mem.assist_cooldown > 0u) {
                        const int cd_w = static_cast<int>(
                            (static_cast<u32>(std::min<u16>(mem.assist_cooldown, kAssistCooldownHit)) * static_cast<u32>(bar_span)) /
                            kAssistCooldownHit);
                        for (int ix = 0; ix < cd_w; ++ix) {
                            const int dx = (t == 0) ? (xr - ix) : (xl + ix);
                            put_fb(dx, by + dy, kPalHudBar, 13u);
                        }
                    }
                }

                // Draw 3rd fighter's name sitting over the top edge of Bar #3 (y = 44..50),
                // matching Capcom's native Point & Partner name placement without touching Bar #2's ruler!
                const char* name = char_hud_name(mem.char_id, mem.is_shadow != 0u);
                const int name_w = static_cast<int>(std::strlen(name)) * 6;
                const int nx = (t == 0) ? (x_base + 5) : (x_base + bar_span - 5 - name_w);
                draw_hud_name(nx, 44, name, is_ko);
            }
        }
    }
}

bool Mvc2TeamSystem::is_vs_screen_active(const MemoryBus& bus) const noexcept {
    if (!is_3v3()) return false;
    if (bus.read8(kAddrInGame) != 1u) return false;
    if (bus.read16(kAddrGameMode) != 0x0004u) return false;
    if (bus.read16(kAddrSelectSubPhase) != 2u) return false;
    // loop_phase: 0 = CharSelect Grid, 2 = 1P Arcade Stage Map ("STAGE 01 DEATH VALLEY"), >=4 = actual VS Screen!
    if (bus.read16(kAddrSelectLoop) < 4u) return false;

    // Keep Apocalypse solo boss VS screen 100% native Capcom
    for (int t = 0; t < 2; ++t) {
        const u16 hw_c0 = bus.read16(kAddrPointBase[static_cast<std::size_t>(t)] + kOffCharId2);
        const u16 hw_c1 = bus.read16(kAddrPartnerBase[static_cast<std::size_t>(t)] + kOffCharId2);
        if (hw_c0 == kCharApocalypse || hw_c1 == kCharApocalypse) return false;
    }
    return true;
}

void Mvc2TeamSystem::render_vs_3v3_overlay_rgba(
    const MemoryBus& bus,
    std::span<const u8> gfx_4bpp,
    int canvas_w,
    int canvas_h,
    std::span<const u16> indexed_fb,
    std::vector<u8>& out_rgba,
    bool clear_canvas) const {
    if (canvas_w <= 0 || canvas_h <= 0) return;
    const std::size_t needed = static_cast<std::size_t>(canvas_w) * static_cast<std::size_t>(canvas_h) * 4u;
    if (clear_canvas || out_rgba.size() != needed) {
        out_rgba.assign(needed, 0u);
    }
    if (!is_vs_screen_active(bus)) return;

    constexpr u32 kRomVsPortAnim  = 0x000F9DE6u; // Verified recomp_part_39.cpp (06744A)
    constexpr u32 kRomVsPortPalP1 = 0x0011A27Cu; // Verified recomp_part_39.cpp (0673FA): 5 pals (160B) per char
    constexpr u32 kRomVsPortPalP2 = 0x0011AE9Cu; // Verified recomp_part_39.cpp (067404): alt 5 pals (160B) per char
    constexpr int kMaxSrcW        = 256;
    constexpr int kMaxSrcH        = 256;
    constexpr int kScaleNum       = 7; // ~78% crisp arcade scale — large & bold, all 3 faces unobstructed!
    constexpr int kScaleDen       = 9;

    const int ox = (canvas_w - kCps2NativeWidth) / 2;
    const bool has_vs_mask = (indexed_fb.size() == static_cast<std::size_t>(canvas_w) * static_cast<std::size_t>(canvas_h));
    // Capcom's "X-MEN vs STREET FIGHTER" metal shutter uses Scroll2 (pal 64..95, prio 6) for the
    // top door AND Scroll1 (pal 32..63, prio 7) for the bottom door slamming toward the center!
    const u16 prio_ctrl = bus.ppu().obj_out_raw()[0x04 / 2];
    const bool sc1_in_front = (static_cast<u8>((prio_ctrl >> 4u) & 7u) >= 6u);
    const bool sc2_in_front = (static_cast<u8>((prio_ctrl >> 8u) & 7u) >= 6u);

    // Sync with Capcom's hardware CRAM fade-in / fade-out brightness (top 4 bits of pal 24 VS logo
    // and Scroll2 pal 64 golden sunrays) so all 6 portraits & 3 names fade smoothly to/from black
    // in 100% frame-exact lockstep instead of popping out abruptly!
    u8 live_bright = 0x0Fu;
    {
        const auto vram = bus.vram();
        const u32 pal_base = bus.ppu().palette_vram_offset();
        u8 max_b = 0u;
        bool found_nonzero = false;
        static constexpr std::array<u32, 2> kProbePals = {24u, 64u};
        for (const u32 pp : kProbePals) {
            for (u32 c = 0u; c < 15u; ++c) {
                const u32 voff = pal_base + (pp * 16u + c) * 2u;
                if (voff + 1u >= vram.size()) continue;
                const u16 w = static_cast<u16>((static_cast<u16>(vram[voff]) << 8u) | vram[voff + 1u]);
                if (w != 0u) {
                    found_nonzero = true;
                    const u8 b = static_cast<u8>((w >> 12u) & 0x0Fu);
                    if (b > max_b) max_b = b;
                }
            }
        }
        if (found_nonzero) {
            live_bright = max_b;
        } else if (state_.vs_screen_frames > 20u) {
            // Capcom cleared CRAM to pure black at end of fade-out -> stay black!
            live_bright = 0u;
        }
    }

    const auto sample_tile_px = [&](u32 tile_code, int px, int py) noexcept -> u8 {
        const std::size_t off = static_cast<std::size_t>(tile_code) * 128u +
                                static_cast<std::size_t>(py) * 8u +
                                static_cast<std::size_t>(px >> 1);
        if (off >= gfx_4bpp.size()) return 15u;
        const u8 packed = gfx_4bpp[off];
        return (px & 1) ? static_cast<u8>((packed >> 4u) & 0x0Fu) : static_cast<u8>(packed & 0x0Fu);
    };

    struct VsMemberSpec {
        u16 char_id = 0u;
        u8  alt_color = 0u;
        u8  is_shadow = 0u;
    };

    const auto resolve_team_members = [&](int t) noexcept -> std::array<VsMemberSpec, 3> {
        const auto& tm = state_.teams[static_cast<std::size_t>(t)];
        const u32 point_base   = kAddrPointBase[static_cast<std::size_t>(t)];
        const u32 partner_base = kAddrPartnerBase[static_cast<std::size_t>(t)];
        const u16 hw_c0 = bus.read16(point_base + kOffCharId2);
        const u16 hw_c1 = bus.read16(partner_base + kOffCharId2);

        std::array<VsMemberSpec, 3> out{};
        out[0] = {hw_c0, bus.read8(point_base + kOffAltColor), 0u};
        out[1] = {hw_c1, bus.read8(partner_base + kOffAltColor), 0u};

        // Preserve Shadow flag for picked human slots
        for (int m = 0; m < 3; ++m) {
            const auto& mem = tm.members[static_cast<std::size_t>(m)];
            if (mem.initialized == 0u) continue;
            if (mem.char_id == hw_c0 && mem.is_shadow != 0u) out[0].is_shadow = 1u;
            if (mem.char_id == hw_c1 && mem.is_shadow != 0u) out[1].is_shadow = 1u;
        }

        // Exact same 3rd-fighter resolution as init_battle_teams() so CPU/human 3rd matches battle 100%!
        bool found_c2 = false;
        if (tm.pick3_stage == 3u) {
            static constexpr std::array<std::size_t, 3> kSearchOrder = {2u, 1u, 0u};
            for (const std::size_t idx : kSearchOrder) {
                const auto& cand = tm.members[idx];
                if (cand.initialized != 0u && cand.char_id != hw_c0 && cand.char_id != hw_c1) {
                    out[2] = {cand.char_id, cand.alt_color, cand.is_shadow};
                    found_c2 = true;
                    break;
                }
            }
        }
        if (!found_c2) {
            out[2] = {pick_distinct_fallback_char(hw_c0, hw_c1, t), static_cast<u8>(t), 0u};
        }
        return out;
    };

    // Reusable scratch buffer for decoding one 5-palette VS portrait at a time (0 = transparent)
    std::vector<u32> src_rgba(static_cast<std::size_t>(kMaxSrcW * kMaxSrcH), 0u);

    const auto draw_vs_portrait = [&](const VsMemberSpec& spec, int slide_px, int dst_y0, bool is_p1) {
        if (spec.char_id > 0x0024u || (spec.char_id & 1u) != 0u) return;
        const u32 anim_ptr = bus.read32(kRomVsPortAnim + static_cast<u32>(spec.char_id) * 2u);
        if (anim_ptr == 0u || anim_ptr >= 0x0037FF00u) return;
        const u32 spr_ptr = bus.read32(anim_ptr + 4u);
        if (spr_ptr == 0u || spr_ptr >= 0x0037FF00u) return;

        const int cnt = std::min<int>(80, static_cast<int>(bus.read16(spr_ptr + 4u)) + 1);
        const u32 pos_ptr = bus.read32(spr_ptr + 6u);
        if (pos_ptr == 0u || pos_ptr >= 0x0037FF00u) return;
        const u16 pos_hdr = bus.read16(pos_ptr);

        // Load all 5 palettes (80 colors) from Capcom's verified VS portrait palette table
        const u32 pal_tbl  = (spec.alt_color != 0u) ? kRomVsPortPalP2 : kRomVsPortPalP1;
        const u32 char_off = static_cast<u32>(spec.char_id) * 0x50u;
        std::array<Rgba8, 80> pal5{};
        for (u32 p = 0u; p < 5u; ++p) {
            for (u32 c = 0u; c < 16u; ++c) {
                if (c == 15u) {
                    pal5[p * 16u + c] = Rgba8{0, 0, 0, 0};
                    continue;
                }
                const u16 w = bus.read16(pal_tbl + char_off + (p * 16u + c) * 2u);
                Rgba8 col = decode_cps2_color(static_cast<u16>(0xF000u | (w & 0x0FFFu)), false);
                if (spec.is_shadow != 0u) {
                    const int lum = (static_cast<int>(col.r) * 77 + static_cast<int>(col.g) * 150 + static_cast<int>(col.b) * 29) >> 8;
                    if (col.r >= 210u && col.g >= 210u && col.b >= 190u) {
                        col = Rgba8{255, 224, 64, 255};
                    } else if (lum >= 150) {
                        col = Rgba8{static_cast<u8>(lum / 5), static_cast<u8>(lum / 4),
                                    static_cast<u8>(std::min(255, (lum * 3) / 5 + 16)), 255};
                    } else {
                        col = Rgba8{static_cast<u8>(lum / 7), static_cast<u8>(lum / 6),
                                    static_cast<u8>(std::min(255, lum / 3 + 8)), 255};
                    }
                }
                pal5[p * 16u + c] = col;
            }
        }

        // Pass 1: tile-level bounding box
        int cx = 0;
        int cy = 0;
        int min_x = 9999;
        int min_y = 9999;
        int max_x = -9999;
        int max_y = -9999;
        u32 p_off = pos_ptr + 2u;
        for (int i = 0; i < cnt; ++i) {
            const u8 sz = bus.read8(spr_ptr + 10u + static_cast<u32>(i) * 4u + 2u);
            const int w = (static_cast<int>(sz & 0x0Fu) + 1) * 16;
            const int h = (static_cast<int>((sz >> 4u) & 0x0Fu) + 1) * 16;
            int dx = 0;
            int dy = 0;
            if (pos_hdr == 0u || i == 0) {
                dx = static_cast<int>(static_cast<i16>(bus.read16(p_off)));
                dy = static_cast<int>(static_cast<i16>(bus.read16(p_off + 2u)));
                p_off += 4u;
            } else {
                dx = static_cast<int>(static_cast<i8>(bus.read8(p_off)));
                dy = static_cast<int>(static_cast<i8>(bus.read8(p_off + 1u)));
                p_off += 2u;
            }
            cx += dx;
            cy += dy;
            min_x = std::min(min_x, cx);
            min_y = std::min(min_y, cy);
            max_x = std::max(max_x, cx + w);
            max_y = std::max(max_y, cy + h);
        }
        if (min_x >= max_x || min_y >= max_y) return;
        const int src_w = std::min<int>(kMaxSrcW, max_x - min_x);
        const int src_h = std::min<int>(kMaxSrcH, max_y - min_y);
        std::fill(src_rgba.begin(), src_rgba.end(), 0u);

        // Pass 2: decode all tiles into src_rgba and measure tight visible pixel bounds
        int vis_min_x = src_w;
        int vis_min_y = src_h;
        int vis_max_x = -1;
        int vis_max_y = -1;
        cx = 0;
        cy = 0;
        p_off = pos_ptr + 2u;
        for (int i = 0; i < cnt; ++i) {
            const u32 ent = spr_ptr + 10u + static_cast<u32>(i) * 4u;
            const u32 code = 0x10000u + static_cast<u32>(bus.read16(ent));
            const u8 sz = bus.read8(ent + 2u);
            const u8 pal_off = bus.read8(ent + 3u) & 0x07u;
            const u32 pal_base = static_cast<u32>(pal_off < 5u ? pal_off : 0u) * 16u;
            const int nx = static_cast<int>(sz & 0x0Fu) + 1;
            const int ny = static_cast<int>((sz >> 4u) & 0x0Fu) + 1;

            int dx = 0;
            int dy = 0;
            if (pos_hdr == 0u || i == 0) {
                dx = static_cast<int>(static_cast<i16>(bus.read16(p_off)));
                dy = static_cast<int>(static_cast<i16>(bus.read16(p_off + 2u)));
                p_off += 4u;
            } else {
                dx = static_cast<int>(static_cast<i8>(bus.read8(p_off)));
                dy = static_cast<int>(static_cast<i8>(bus.read8(p_off + 1u)));
                p_off += 2u;
            }
            cx += dx;
            cy += dy;

            for (int ty = 0; ty < ny; ++ty) {
                const int base_y = (cy - min_y) + ty * 16;
                if (base_y >= src_h || base_y + 16 <= 0) continue;
                for (int tx = 0; tx < nx; ++tx) {
                    const u32 tile_code = (code & ~0x0Fu) + ((code + static_cast<u32>(tx)) & 0x0Fu) +
                                          static_cast<u32>(ty) * 0x10u;
                    const int base_x = (cx - min_x) + tx * 16;
                    for (int py = 0; py < 16; ++py) {
                        const int sy = base_y + py;
                        if (sy < 0 || sy >= src_h) continue;
                        for (int px = 0; px < 16; ++px) {
                            const int sx = base_x + px;
                            if (sx < 0 || sx >= src_w) continue;
                            const u8 cidx = sample_tile_px(tile_code, px, py);
                            if (cidx == 15u) continue;
                            const Rgba8 col = pal5[pal_base + cidx];
                            const u32 packed = static_cast<u32>(col.r) |
                                               (static_cast<u32>(col.g) << 8u) |
                                               (static_cast<u32>(col.b) << 16u) |
                                               0xFF000000u;
                            src_rgba[static_cast<std::size_t>(sy * kMaxSrcW + sx)] = packed;
                            vis_min_x = std::min(vis_min_x, sx);
                            vis_min_y = std::min(vis_min_y, sy);
                            vis_max_x = std::max(vis_max_x, sx);
                            vis_max_y = std::max(vis_max_y, sy);
                        }
                    }
                }
            }
        }
        if (vis_min_x > vis_max_x || vis_min_y > vis_max_y) return;

        // Pass 3: crisp scaled blit (~78%) flush against outer screen edge (zero floating crop line!),
        // aligned by each character's actual face/forehead top so tall ears/capes/fur collars
        // (Wolverine, Gambit, Magneto, Sabretooth) lift cleanly and leave room for big teammates!
        static constexpr std::array<int, 19> kVsFaceTopPx = {
            26, // 0x00 Wolverine (mask ears & claws above head)
             5, // 0x02 Cyclops
             7, // 0x04 Storm
             7, // 0x06 Rogue
            21, // 0x08 Gambit (spiky hair above head)
            56, // 0x0A Sabretooth (tall white fur collar above face)
            12, // 0x0C Juggernaut
            34, // 0x0E Magneto (tall purple cape above helmet)
             4, // 0x10 Apocalypse
             2, // 0x12 Ryu
             2, // 0x14 Ken
             2, // 0x16 Chun-Li
             2, // 0x18 Dhalsim
            14, // 0x1A Zangief (mohawk)
             6, // 0x1C M. Bison
             4, // 0x1E Akuma
             4, // 0x20 Charlie
             2, // 0x22 Cammy
             2  // 0x24 Zero Chun-Li
        };
        const std::size_t cid_slot = static_cast<std::size_t>(spec.char_id >> 1u);
        const int face_top_src = (cid_slot < kVsFaceTopPx.size()) ? kVsFaceTopPx[cid_slot] : 4;
        const int face_top_dst = (face_top_src * kScaleNum) / kScaleDen;

        const int crop_w = vis_max_x - vis_min_x + 1;
        const int crop_h = vis_max_y - vis_min_y + 1;
        const int dst_w  = std::max(1, (crop_w * kScaleNum) / kScaleDen);
        const int dst_h  = std::max(1, (crop_h * kScaleNum) / kScaleDen);
        const int dst_x0 = is_p1
            ? (ox - slide_px)
            : (ox + kCps2NativeWidth - dst_w + slide_px);
        const int draw_y0 = dst_y0 - face_top_dst;
        const bool flip_x = is_p1;

        for (int dy = 0; dy < dst_h; ++dy) {
            const int y = draw_y0 + dy;
            if (y < 0 || y >= canvas_h) continue;
            const int sy = vis_min_y + (dy * kScaleDen) / kScaleNum;
            if (sy < vis_min_y || sy > vis_max_y) continue;
            for (int dx = 0; dx < dst_w; ++dx) {
                const int x = dst_x0 + dx;
                if (x < 0 || x >= canvas_w) continue;
                const std::size_t fb_idx = static_cast<std::size_t>(y * canvas_w + x);
                // Preserve Capcom's native VS logo (OBJ pal 24), top-bar HUD text ("PRESS START" /
                // "INSERT COIN" at y < 28 on OBJ pal 0..3 or Scroll1 pal 32..39), AND both halves
                // of the closing X-MEN metal shutter (Scroll1 pal 32..63 + Scroll2 pal 64..95)
                // IN FRONT OF all 6 portraits!
                if (has_vs_mask) {
                    const u16 fb_px  = indexed_fb[fb_idx];
                    const u16 fb_pal = static_cast<u16>(fb_px >> 8u);
                    const u16 fb_col = static_cast<u16>(fb_px & 0x0Fu);
                    if (fb_col != 15u &&
                        (fb_pal == 24u ||
                         (y < 28 && (fb_pal <= 3u || (fb_pal >= 32u && fb_pal < 40u))) ||
                         (sc1_in_front && fb_pal >= 32u && fb_pal < 64u) ||
                         (sc2_in_front && fb_pal >= 64u && fb_pal < 96u))) {
                        continue;
                    }
                }
                const int sx_rel = (dx * kScaleDen) / kScaleNum;
                const int sx = flip_x ? (vis_max_x - sx_rel) : (vis_min_x + sx_rel);
                if (sx < vis_min_x || sx > vis_max_x) continue;
                const u32 px_val = src_rgba[static_cast<std::size_t>(sy * kMaxSrcW + sx)];
                if (px_val == 0u) continue;
                const std::size_t out_off = fb_idx * 4u;
                out_rgba[out_off + 0u] = static_cast<u8>(px_val & 0xFFu);
                out_rgba[out_off + 1u] = static_cast<u8>((px_val >> 8u) & 0xFFu);
                out_rgba[out_off + 2u] = static_cast<u8>((px_val >> 16u) & 0xFFu);
                out_rgba[out_off + 3u] = 255u;
            }
        }
    };

    // 3-tier VS cascade:
    // Slot 0 (Point) flush to Capcom's original screen edges (0) so back-edge artwork crops stay hidden;
    // Slot 1 (Assist 1) mid-stepped (+28), Slot 2 (Assist 2) bottom-outer (-10)!
    static constexpr std::array<int, 3> kSlotY        = {-4, 62, 134};
    static constexpr std::array<int, 3> kSlotInwardPx = {0, 28, -10};
    static constexpr int kSlideTotalFrames            = 14;
    static constexpr int kSlideDistancePx             = 170;

    const int cur_frame = static_cast<int>(state_.vs_screen_frames);
    // Capcom's authentic slow inward drift (L_0674C4: +-0x1C00 ~= 0.11 px/f):
    // start 8px further out and drift smoothly inward over ~72 frames!
    const int drift_in = (cur_frame > kSlideTotalFrames)
        ? std::min(8, (cur_frame - kSlideTotalFrames) / 9)
        : 0;

    for (int t = 0; t < 2; ++t) {
        const auto members = resolve_team_members(t);
        const bool is_p1 = (t == 0);

        // Draw back-to-front: Slot 0 (top/back) -> Slot 1 (mid) -> Slot 2 (bottom/front)
        for (int s = 0; s < 3; ++s) {
            const int local_f = std::clamp(cur_frame - s * 2, 0, kSlideTotalFrames);
            const int rem = kSlideTotalFrames - local_f;
            // Smooth quadratic ease-out slide-in + pyramid inward offset + Capcom slow inward drift
            const int slide = (kSlideDistancePx * rem * rem) / (kSlideTotalFrames * kSlideTotalFrames) +
                              (8 - drift_in) - kSlotInwardPx[static_cast<std::size_t>(s)];
            draw_vs_portrait(members[static_cast<std::size_t>(s)], slide, kSlotY[static_cast<std::size_t>(s)], is_p1);
        }

        // Spec 028: Highlight selected Point fighter ("1ST") when holding LB/LT on the VS screen
        const u8 pick = state_.teams[static_cast<std::size_t>(t)].vs_order_pick;
        if (pick == 1u || pick == 2u) {
            const int bx = is_p1 ? (ox + 18) : (ox + kCps2NativeWidth - 46);
            const int by = kSlotY[pick] + 22;
            draw_xmvsf_arcade_text(out_rgba, canvas_w, canvas_h, bx, by, "1ST",
                                   ArcadeTextPalette::GoldFire, 1, -1, 255u);
        }
    }

    if (cur_frame >= kSlideTotalFrames && live_bright >= 6u) {
        static constexpr const char* kHint = "LB/LT:ORDER";
        const int hw = measure_xmvsf_arcade_text_w(kHint, 1);
        draw_xmvsf_arcade_text(out_rgba, canvas_w, canvas_h, (canvas_w - hw) / 2, canvas_h - 13,
                               kHint, ArcadeTextPalette::ElectricCyan, 1, -1, 235u);
    }

    // Apply Capcom's live CRAM fade brightness uniformly across all 6 portraits
    // (including Shadow tinting) so fade-in and fade-out match Capcom's background & VS logo 1:1!
    if (live_bright < 0x0Fu) {
        for (std::size_t i = 0u; i + 3u < out_rgba.size(); i += 4u) {
            if (out_rgba[i + 3u] == 0u) continue;
            out_rgba[i + 0u] = static_cast<u8>((static_cast<u32>(out_rgba[i + 0u]) * live_bright) / 15u);
            out_rgba[i + 1u] = static_cast<u8>((static_cast<u32>(out_rgba[i + 1u]) * live_bright) / 15u);
            out_rgba[i + 2u] = static_cast<u8>((static_cast<u32>(out_rgba[i + 2u]) * live_bright) / 15u);
        }
    }
}

} // namespace xmvsf::hal
