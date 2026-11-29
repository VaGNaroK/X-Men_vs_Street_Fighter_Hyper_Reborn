#include "xmvsf/hal/mvc2_team_system.hpp"
#include "xmvsf/hal/ppu_regs.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdio>
#include <string>

namespace xmvsf::hal {

namespace {

// ============================================================================
// Verified XMVSF (Euro 961023) CPS-2 Work RAM & ROM Table Addresses (A5 = 0xFF8000)
// ============================================================================
constexpr u32 kAddrRoundState     = 0xFF5000u; // -$3000(A5): 0x08 = active fighting round
constexpr u32 kAddrActivePlayers  = 0xFF5101u; // -$2EFF(A5): bit 0 = P1 joined, bit 1 = P2 joined
constexpr u32 kAddrGameMode       = 0xFF5104u; // -$2EFC(A5): 0x04 = CharSelect, 0x08 = Battle
constexpr u32 kAddrSelectSubPhase = 0xFF5144u; // $4(A6): 2 = active select loop
constexpr u32 kAddrSelectLoop     = 0xFF5146u; // $6(A6): 0 = picking teams
constexpr u32 kAddrSelectDoneMask = 0xFF5150u; // $10(A6): bit 0 = P1 finished, bit 1 = P2 finished

constexpr std::array<u32, 2> kAddrCursorBase = {0xFF5180u, 0xFF51A0u}; // P1 / P2 select cursors
// Fighter structs: [0]=P1 Slot A, [1]=P2 Slot A, [2]=P1 Slot B, [3]=P2 Slot B
constexpr std::array<u32, 4> kAddrFighterBase = {0xFF4000u, 0xFF4400u, 0xFF4800u, 0xFF4C00u};
constexpr std::array<u32, 4> kAddrTeamCharMirror = {0xFF50B0u, 0xFF50B4u, 0xFF50B2u, 0xFF50B6u};
constexpr std::array<u32, 4> kAddrFighterCramPal = {0x914180u, 0x9141E0u, 0x914240u, 0x9142A0u};

// Verified Fighter struct offsets from recomp_out/recomp_part_02.cpp (sub_00FEB2 / sub_00E3FC)
constexpr u32 kOffSubState     = 0x0004u; // long
constexpr u32 kOffHurtState    = 0x0006u; // word
constexpr u32 kOffHurtSub      = 0x0008u; // word
constexpr u32 kOffVelX         = 0x0014u; // long
constexpr u32 kOffAccX         = 0x0018u; // long
constexpr u32 kOffVelY         = 0x001Cu; // long
constexpr u32 kOffAccY         = 0x0020u; // long
constexpr u32 kOffSpriteBank   = 0x0047u; // byte: rom[0x08A964 + char_id2 + 1]
constexpr u32 kOffHitstopWord  = 0x004Eu; // word
constexpr u32 kOffCharId2      = 0x0052u; // word: doubled char ID (0x00..0x24)
constexpr u32 kOffHitboxTbl    = 0x0068u; // long: rom32[0x08A9D6 + char_id2 * 2]
constexpr u32 kOffAnimTbl      = 0x006Cu; // long: rom32[0x08A98A + char_id2 * 2]
constexpr u32 kOffHitstopByte  = 0x0085u; // byte
constexpr u32 kOffActionState  = 0x00A0u; // byte
constexpr u32 kOffBodyWidth    = 0x00ABu; // byte: rom16[0x08AFEC + char_id2] & 0xFF
constexpr u32 kOffSideFlag     = 0x00AEu; // byte: 1 = Street Fighter side, 0 = X-Men side
constexpr u32 kOffWeightProp   = 0x00B9u; // byte: rom16[0x08BC6C + char_id2] & 0xFF
constexpr u32 kOffHitstun      = 0x00D5u; // byte
constexpr u32 kOffHitFlag      = 0x00D7u; // byte
constexpr u32 kOffArmorFlag    = 0x00D9u; // byte: ($250 & 0x84) != 0
constexpr u32 kOffFighterHp    = 0x0210u; // word: green HP (0..144)
constexpr u32 kOffAltColor     = 0x0217u; // byte: 0 = P1 color, 1 = alt color
constexpr u32 kOffFighterRedHp = 0x021Au; // word: red recoverable HP cap (0..144)
constexpr u32 kOffTaggedOut    = 0x0220u; // byte: 0 = active on-screen, 1 = tagged out
constexpr u32 kOffSlotRole     = 0x0221u; // byte: 0 = primary, 1 = partner
constexpr u32 kOffPartnerChar  = 0x0222u; // word: partner's doubled char ID
constexpr u32 kOffCramPalPtr   = 0x0228u; // long: CRAM palette base (0x914180/1E0/240/2A0)
constexpr u32 kOffCharMask     = 0x0250u; // long: 1 << ((id == 0x24 ? 0x16 : id) >> 1)

// Verified ROM Character Metadata & Palette Tables
constexpr u32 kRomTblSpriteBank = 0x0008A964u;
constexpr u32 kRomTblAnimPtr    = 0x0008A98Au;
constexpr u32 kRomTblHitboxPtr  = 0x0008A9D6u;
constexpr u32 kRomTblBodyWidth  = 0x0008AFECu;
constexpr u32 kRomTblWeightProp = 0x0008BC6Cu;
constexpr u32 kRomTblPalettes   = 0x001145A8u; // Verified at 009F6A (sub_009F64): 3 palettes (0x60 bytes) per variant

constexpr u16 kMaxHp           = 0x0090u; // 144
constexpr u16 kCharRogue       = 0x0006u;
constexpr u16 kCharApocalypse  = 0x0010u;
constexpr u16 kCharChunLi      = 0x0016u;
constexpr u16 kCharZeroChunLi  = 0x0024u;

// Valid playable roster doubled IDs (excludes 0x10 Apocalypse boss)
constexpr std::array<u16, 17> kPlayableRoster = {
    0x00u, 0x02u, 0x04u, 0x06u, 0x08u, 0x0Au, 0x0Cu, 0x0Eu,
    0x12u, 0x14u, 0x16u, 0x18u, 0x1Au, 0x1Cu, 0x1Eu, 0x20u, 0x22u
};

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
    if (a == b) return true;
    // Treat Chun-Li (0x16) and Zero Chun-Li (0x24) as distinct enough to allow, or exact ID match only:
    return false;
}

[[nodiscard]] int hw_slot_index(int team_idx, int hw_ab) noexcept {
    return ((hw_ab & 1) == 0 ? 0 : 2) + (team_idx & 1);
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

struct Col4 { u8 r, g, b, a; };

void put_px(std::vector<u8>& buf, int w, int h, int x, int y, Col4 c) noexcept {
    if (x < 0 || y < 0 || x >= w || y >= h || c.a == 0u) return;
    const std::size_t off = (static_cast<std::size_t>(y) * static_cast<std::size_t>(w) + static_cast<std::size_t>(x)) * 4u;
    if (c.a == 255u || buf[off + 3u] == 0u) {
        buf[off + 0u] = c.r;
        buf[off + 1u] = c.g;
        buf[off + 2u] = c.b;
        buf[off + 3u] = c.a;
        return;
    }
    const u32 sa = c.a;
    const u32 inv = 255u - sa;
    buf[off + 0u] = static_cast<u8>((c.r * sa + buf[off + 0u] * inv) / 255u);
    buf[off + 1u] = static_cast<u8>((c.g * sa + buf[off + 1u] * inv) / 255u);
    buf[off + 2u] = static_cast<u8>((c.b * sa + buf[off + 2u] * inv) / 255u);
    buf[off + 3u] = static_cast<u8>(std::min<u32>(255u, sa + (buf[off + 3u] * inv) / 255u));
}

void fill_rect(std::vector<u8>& buf, int w, int h, int x0, int y0, int rw, int rh, Col4 c) noexcept {
    const int x1 = std::min(w, x0 + rw);
    const int y1 = std::min(h, y0 + rh);
    for (int y = std::max(0, y0); y < y1; ++y) {
        for (int x = std::max(0, x0); x < x1; ++x) {
            put_px(buf, w, h, x, y, c);
        }
    }
}

void stroke_rect(std::vector<u8>& buf, int w, int h, int x0, int y0, int rw, int rh, Col4 c) noexcept {
    fill_rect(buf, w, h, x0, y0, rw, 1, c);
    fill_rect(buf, w, h, x0, y0 + rh - 1, rw, 1, c);
    fill_rect(buf, w, h, x0, y0, 1, rh, c);
    fill_rect(buf, w, h, x0 + rw - 1, y0, 1, rh, c);
}

void draw_str5(std::vector<u8>& buf, int w, int h, int x, int y, const std::string& s, Col4 fg) noexcept {
    int cx = x;
    const Col4 sh{6, 10, 22, 235};
    for (char ch : s) {
        const auto& rows = glyph5(ch);
        for (int ry = 0; ry < 7; ++ry) {
            const u8 bits = rows[static_cast<std::size_t>(ry)];
            for (int rx = 0; rx < 5; ++rx) {
                if ((bits & (0x10u >> rx)) != 0u) {
                    put_px(buf, w, h, cx + rx + 1, y + ry + 1, sh);
                    put_px(buf, w, h, cx + rx, y + ry, fg);
                }
            }
        }
        cx += 6;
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
    for (u32 i = 0u; i < num_words; ++i) {
        const u16 dst_old = bus.read16(cram_dest + i * 2u);
        const u16 src_rgb = bus.read16(src_addr + i * 2u);
        const u16 bright  = (dst_old & 0xF000u) != 0u ? (dst_old & 0xF000u) : 0xF000u;
        bus.write16(cram_dest + i * 2u, static_cast<u16>(bright | (src_rgb & 0x0FFFu)));
    }
}

void Mvc2TeamSystem::load_member_into_inactive_slot(
    MemoryBus& bus,
    int team_idx,
    int hw_slot,
    u8 member_idx) noexcept {
    auto& tm = state_.teams[static_cast<std::size_t>(team_idx & 1)];
    if (member_idx >= 3u) return;
    auto& mem = tm.members[member_idx];

    const int flat_slot = hw_slot_index(team_idx, hw_slot);
    const int other_slot = hw_slot_index(team_idx, 1 - hw_slot);
    const u32 fbase = kAddrFighterBase[static_cast<std::size_t>(flat_slot)];
    const u32 obase = kAddrFighterBase[static_cast<std::size_t>(other_slot)];
    const u16 cid   = mem.char_id;

    // 1. Update core character ID & ROM table pointers (verified at 01002A..0100DE in sub_00FEB2)
    bus.write16(fbase + kOffCharId2, cid);
    bus.write8(fbase + kOffAltColor, mem.alt_color);
    bus.write8(fbase + kOffSpriteBank, bus.read8(kRomTblSpriteBank + static_cast<u32>(cid) + 1u));
    bus.write32(fbase + kOffAnimTbl, bus.read32(kRomTblAnimPtr + static_cast<u32>(cid) * 2u));
    bus.write32(fbase + kOffHitboxTbl, bus.read32(kRomTblHitboxPtr + static_cast<u32>(cid) * 2u));
    bus.write8(fbase + kOffBodyWidth, static_cast<u8>(bus.read16(kRomTblBodyWidth + cid) & 0xFFu));
    bus.write8(fbase + kOffWeightProp, static_cast<u8>(bus.read16(kRomTblWeightProp + cid) & 0xFFu));

    const u16 bit_id = (cid == kCharZeroChunLi) ? kCharChunLi : cid;
    const u32 char_mask = 1u << (bit_id >> 1);
    bus.write32(fbase + kOffCharMask, char_mask);
    bus.write8(fbase + kOffSideFlag, (char_mask & 0x0007FE00u) != 0u ? 1u : 0u);
    bus.write8(fbase + kOffArmorFlag, (char_mask & 0x00000084u) != 0u ? 1u : 0u);

    // 2. Clear transient combat/KO state & character-private scratch ($340..$3FF)
    bus.write32(fbase + kOffSubState, 0u);
    bus.write16(fbase + kOffHurtState, 0u);
    bus.write16(fbase + kOffHurtSub, 0u);
    bus.write32(fbase + kOffVelX, 0u);
    bus.write32(fbase + kOffAccX, 0u);
    bus.write32(fbase + kOffVelY, 0u);
    bus.write32(fbase + kOffAccY, 0u);
    bus.write16(fbase + kOffHitstopWord, 0u);
    bus.write8(fbase + kOffHitstopByte, 0u);
    bus.write8(fbase + kOffActionState, 0u);
    bus.write8(fbase + kOffHitstun, 0u);
    bus.write8(fbase + kOffHitFlag, 0u);
    for (u32 off = 0x0340u; off < 0x0400u; off += 4u) {
        bus.write32(fbase + off, 0u);
    }

    // 3. Restore member's exact HP/RedHP & mark tagged-out (ready for KO-swap or Tag-In!)
    bus.write16(fbase + kOffFighterHp, mem.green_hp);
    bus.write16(fbase + kOffFighterRedHp, mem.red_hp);
    bus.write8(fbase + kOffTaggedOut, 1u);
    bus.write8(fbase + kOffSlotRole, 1u);

    // 4. Sync partner metadata on active Point & mirror table
    bus.write16(obase + kOffPartnerChar, cid);
    bus.write16(kAddrTeamCharMirror[static_cast<std::size_t>(flat_slot)], cid);

    // 5. Upload character's 3 CRAM palettes into this slot's OBJ palette block
    const u32 cram_ptr = bus.read32(fbase + kOffCramPalPtr);
    const u32 cram_dest = (cram_ptr >= 0x914000u && cram_ptr < 0x914400u)
        ? cram_ptr : kAddrFighterCramPal[static_cast<std::size_t>(flat_slot)];
    load_char_cram_palettes(bus, cram_dest, cid, mem.alt_color);

    tm.slot_member[static_cast<std::size_t>(hw_slot & 1)] = member_idx;
    mem.role = static_cast<u8>(FighterRoleState::Inactive);
    mem.initialized = 1u;
    tm.promo_timer = 90u;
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
            const int partner_flat = hw_slot_index(p, 1);
            bus.write16(kAddrFighterBase[static_cast<std::size_t>(partner_flat)] + kOffCharId2, start3);
            bus.write16(kAddrTeamCharMirror[static_cast<std::size_t>(partner_flat)], start3);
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
        const u32 cur_base   = kAddrCursorBase[static_cast<std::size_t>(p)];
        const u16 state_word = bus.read16(cur_base + 0x04u);

        const int point_flat   = hw_slot_index(p, 0);
        const int partner_flat = hw_slot_index(p, 1);
        const u32 point_base   = kAddrFighterBase[static_cast<std::size_t>(point_flat)];
        const u32 partner_base = kAddrFighterBase[static_cast<std::size_t>(partner_flat)];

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
                bus.write16(kAddrTeamCharMirror[static_cast<std::size_t>(partner_flat)], tm.members[1].char_id);

                tm.pick3_stage = 3u;
            }
        }
    }
}

void Mvc2TeamSystem::init_battle_teams(MemoryBus& bus) noexcept {
    for (int t = 0; t < 2; ++t) {
        auto& tm = state_.teams[static_cast<std::size_t>(t)];
        const u32 slot_a = kAddrFighterBase[static_cast<std::size_t>(hw_slot_index(t, 0))];
        const u32 slot_b = kAddrFighterBase[static_cast<std::size_t>(hw_slot_index(t, 1))];

        const u16 hw_c0 = bus.read16(slot_a + kOffCharId2);
        const u16 hw_c1 = bus.read16(slot_b + kOffCharId2);

        tm.members[0].char_id     = hw_c0;
        tm.members[0].alt_color   = bus.read8(slot_a + kOffAltColor);
        tm.members[0].green_hp    = bus.read16(slot_a + kOffFighterHp);
        tm.members[0].red_hp      = bus.read16(slot_a + kOffFighterRedHp);
        tm.members[0].role        = static_cast<u8>(FighterRoleState::Point);
        tm.members[0].initialized = 1u;

        tm.members[1].char_id     = hw_c1;
        tm.members[1].alt_color   = bus.read8(slot_b + kOffAltColor);
        tm.members[1].green_hp    = bus.read16(slot_b + kOffFighterHp);
        tm.members[1].red_hp      = bus.read16(slot_b + kOffFighterRedHp);
        tm.members[1].role        = static_cast<u8>(FighterRoleState::Inactive);
        tm.members[1].initialized = 1u;

        // If player picked a 3rd member on Select Screen (pick3_stage == 3), keep it!
        // Otherwise (CPU team, Attract demo, or toggled 3v3 mid-match), pick a deterministic 3rd fighter.
        if (tm.pick3_stage != 3u || tm.members[2].initialized == 0u ||
            tm.members[2].char_id == hw_c0 || tm.members[2].char_id == hw_c1) {
            tm.members[2].char_id   = pick_distinct_fallback_char(hw_c0, hw_c1, t);
            tm.members[2].alt_color = static_cast<u8>(t);
        }
        tm.members[2].green_hp        = kMaxHp;
        tm.members[2].red_hp          = kMaxHp;
        tm.members[2].role            = static_cast<u8>(FighterRoleState::Inactive);
        tm.members[2].assist_cooldown = 0u;
        tm.members[2].red_regen_tick  = 0u;
        tm.members[2].initialized     = 1u;

        tm.slot_member         = {0u, 1u};
        tm.point_index         = 0u;
        tm.active_assist_index = 0xFFu;
        tm.promo_timer         = 0u;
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
            handle_char_select_pre(bus);
        }
        return;
    }

    state_.in_char_select = 0u;

    const u8 round_state = bus.read8(kAddrRoundState);
    if (game_mode == 0x0008u && round_state == 0x08u) {
        if (state_.battle_initialized == 0u) {
            init_battle_teams(bus);
        }
        state_.in_battle = 1u;
    } else {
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

    // Live 3v3 battle sync: HP mirror, off-screen red HP regen, and 3-Member KO Auto-Promotion!
    for (int t = 0; t < 2; ++t) {
        auto& tm = state_.teams[static_cast<std::size_t>(t)];
        if (tm.promo_timer > 0u) --tm.promo_timer;

        const u32 base_a = kAddrFighterBase[static_cast<std::size_t>(hw_slot_index(t, 0))];
        const u32 base_b = kAddrFighterBase[static_cast<std::size_t>(hw_slot_index(t, 1))];

        const u16 hp_a   = bus.read16(base_a + kOffFighterHp);
        const u16 red_a  = bus.read16(base_a + kOffFighterRedHp);
        const u8  out_a  = bus.read8(base_a + kOffTaggedOut);

        const u16 hp_b   = bus.read16(base_b + kOffFighterHp);
        const u16 red_b  = bus.read16(base_b + kOffFighterRedHp);
        const u8  out_b  = bus.read8(base_b + kOffTaggedOut);

        const u8 ma = tm.slot_member[0];
        const u8 mb = tm.slot_member[1];

        if (ma < 3u) {
            tm.members[ma].green_hp = hp_a;
            tm.members[ma].red_hp   = red_a;
            if (hp_a == 0u) tm.members[ma].role = static_cast<u8>(FighterRoleState::Ko);
            else if (out_a == 0u) {
                tm.members[ma].role = static_cast<u8>(FighterRoleState::Point);
                tm.point_index = ma;
            } else {
                tm.members[ma].role = static_cast<u8>(FighterRoleState::Inactive);
            }
        }
        if (mb < 3u) {
            tm.members[mb].green_hp = hp_b;
            tm.members[mb].red_hp   = red_b;
            if (hp_b == 0u) tm.members[mb].role = static_cast<u8>(FighterRoleState::Ko);
            else if (out_b == 0u) {
                tm.members[mb].role = static_cast<u8>(FighterRoleState::Point);
                tm.point_index = mb;
            } else {
                tm.members[mb].role = static_cast<u8>(FighterRoleState::Inactive);
            }
        }

        // Passive red-HP regeneration & assist cooldown decay for off-screen benched 3rd member
        for (u8 m = 0u; m < 3u; ++m) {
            if (tm.members[m].assist_cooldown > 0u) --tm.members[m].assist_cooldown;
            if (m != ma && m != mb) {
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

        // 3-Member KO Auto-Promotion:
        // If one HW slot is KO'd & tagged-out while the other HW slot is alive & active on-screen,
        // load the living 3rd member into the dead HW slot so Capcom's native sub_00E3FC KO-swap
        // brings in Member #3 seamlessly when Member #2 is eventually defeated!
        int dead_hw = -1;
        if (hp_a == 0u && out_a != 0u && hp_b > 0u && out_b == 0u) {
            dead_hw = 0;
        } else if (hp_b == 0u && out_b != 0u && hp_a > 0u && out_a == 0u) {
            dead_hw = 1;
        }

        if (dead_hw >= 0) {
            const u8 alive_m = tm.slot_member[static_cast<std::size_t>(1 - dead_hw)];
            for (u8 m = 0u; m < 3u; ++m) {
                if (m != alive_m && m != tm.slot_member[static_cast<std::size_t>(dead_hw)] &&
                    tm.members[m].role != static_cast<u8>(FighterRoleState::Ko) &&
                    tm.members[m].green_hp > 0u) {
                    load_member_into_inactive_slot(bus, t, dead_hw, m);
                    break;
                }
            }
        }
    }
}

bool Mvc2TeamSystem::needs_overlay() const noexcept {
    if (mode_ != TeamMode::Mvc2_3v3) return false;
    return state_.in_char_select != 0u || state_.in_battle != 0u;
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

    // 1. Character Select 3-Pick Team Strip & Prompt
    if (state_.in_char_select != 0u) {
        // Top-center compact "3V3 MVC2 MODE" badge
        const std::string hdr = "3V3 MVC2 TEAM SELECT";
        const int hw = static_cast<int>(hdr.size()) * 6 + 10;
        const int hx = (canvas_w - hw) / 2;
        fill_rect(out_rgba, canvas_w, canvas_h, hx, 2, hw, 11, Col4{12, 24, 58, 220});
        stroke_rect(out_rgba, canvas_w, canvas_h, hx, 2, hw, 11, Col4{72, 224, 255, 240});
        draw_str5(out_rgba, canvas_w, canvas_h, hx + 5, 4, hdr, Col4{255, 232, 96, 255});

        for (int p = 0; p < 2; ++p) {
            const auto& tm = state_.teams[static_cast<std::size_t>(p)];
            if (tm.pick3_stage == 0u) continue;

            const int bx = (p == 0) ? (ox + 6) : (ox + kCps2NativeWidth - 150);
            const int by = 198;
            fill_rect(out_rgba, canvas_w, canvas_h, bx, by, 144, 22, Col4{10, 18, 44, 228});
            const Col4 brd = (tm.pick3_stage == 2u) ? Col4{255, 212, 56, 255} : Col4{84, 228, 255, 230};
            stroke_rect(out_rgba, canvas_w, canvas_h, bx, by, 144, 22, brd);

            if (tm.dup_warn_timer > 0u) {
                draw_str5(out_rgba, canvas_w, canvas_h, bx + 6, by + 3, "PICK DIFFERENT 3RD!", Col4{255, 96, 96, 255});
            } else if (tm.pick3_stage == 2u) {
                draw_str5(out_rgba, canvas_w, canvas_h, bx + 6, by + 3, "PICK 3RD FIGHTER!", Col4{255, 236, 92, 255});
            } else {
                draw_str5(out_rgba, canvas_w, canvas_h, bx + 6, by + 3, "3V3 TEAM READY!", Col4{118, 255, 176, 255});
            }

            char strip[48]{};
            const char* n0 = char_short_name(tm.members[0].char_id, tm.members[0].is_shadow != 0u);
            const char* n1 = char_short_name(tm.members[1].char_id, tm.members[1].is_shadow != 0u);
            const char* n2 = (tm.pick3_stage >= 3u)
                ? char_short_name(tm.members[2].char_id, tm.members[2].is_shadow != 0u)
                : "???";
            std::snprintf(strip, sizeof(strip), "1:%s 2:%s 3:%s", n0, n1, n2);
            draw_str5(out_rgba, canvas_w, canvas_h, bx + 4, by + 13, strip, Col4{180, 238, 255, 255});
        }
        return;
    }

    // 2. Live 3v3 Stacked Reserve HUD (replaces native single-partner strip cleanly at y = 25..45)
    if (state_.in_battle != 0u) {
        for (int t = 0; t < 2; ++t) {
            const auto& tm = state_.teams[static_cast<std::size_t>(t)];

            // Collect the 2 non-Point reserve members in deterministic order (Assist 1, Assist 2)
            std::array<u8, 2> res_idx{};
            int rcount = 0;
            for (u8 off = 1u; off <= 2u; ++off) {
                const u8 idx = static_cast<u8>((tm.point_index + off) % 3u);
                if (rcount < 2) res_idx[static_cast<std::size_t>(rcount++)] = idx;
            }

            const int panel_w = 144;
            const int panel_x = (t == 0) ? (ox + 18) : (ox + kCps2NativeWidth - 18 - panel_w);
            const int panel_y = 26;

            // Subtle backing panel covering the native single-partner bar cleanly
            fill_rect(out_rgba, canvas_w, canvas_h, panel_x, panel_y, panel_w, 20, Col4{8, 14, 30, 205});
            stroke_rect(out_rgba, canvas_w, canvas_h, panel_x, panel_y, panel_w, 20, Col4{52, 132, 210, 210});

            for (int r = 0; r < 2; ++r) {
                const u8 mi = res_idx[static_cast<std::size_t>(r)];
                const auto& mem = tm.members[mi];
                const bool is_ko = (mem.role == static_cast<u8>(FighterRoleState::Ko) || mem.green_hp == 0u);
                const bool in_hw = (mi == tm.slot_member[0] || mi == tm.slot_member[1]);

                const int ry = panel_y + 2 + r * 9;
                const char* tag_name = char_short_name(mem.char_id, mem.is_shadow != 0u);
                char tag_buf[16]{};
                std::snprintf(tag_buf, sizeof(tag_buf), "A%d:%s", r + 1, tag_name);

                const int bar_w = 88;
                const int bar_h = 6;
                const int text_x = (t == 0) ? (panel_x + 3) : (panel_x + panel_w - 46);
                const int bar_x  = (t == 0) ? (panel_x + 52) : (panel_x + 4);

                const Col4 txt_col = is_ko ? Col4{140, 88, 92, 220}
                                   : in_hw ? Col4{255, 240, 128, 255}
                                           : Col4{140, 232, 255, 245};
                draw_str5(out_rgba, canvas_w, canvas_h, text_x, ry, tag_buf, txt_col);

                // Bar background
                fill_rect(out_rgba, canvas_w, canvas_h, bar_x, ry, bar_w, bar_h, Col4{28, 14, 20, 240});
                stroke_rect(out_rgba, canvas_w, canvas_h, bar_x, ry, bar_w, bar_h,
                            is_ko ? Col4{110, 44, 48, 220} : Col4{180, 212, 244, 220});

                if (!is_ko) {
                    const int inner_w = bar_w - 2;
                    const int red_w = std::clamp((static_cast<int>(mem.red_hp) * inner_w) / static_cast<int>(kMaxHp), 0, inner_w);
                    const int grn_w = std::clamp((static_cast<int>(mem.green_hp) * inner_w) / static_cast<int>(kMaxHp), 0, inner_w);

                    if (t == 0) {
                        // P1 bars fill left-to-right (towards center timer, matching CPS-2 HUD)
                        if (red_w > 0) fill_rect(out_rgba, canvas_w, canvas_h, bar_x + 1 + (inner_w - red_w), ry + 1, red_w, bar_h - 2, Col4{212, 48, 52, 255});
                        if (grn_w > 0) fill_rect(out_rgba, canvas_w, canvas_h, bar_x + 1 + (inner_w - grn_w), ry + 1, grn_w, bar_h - 2, Col4{76, 236, 112, 255});
                    } else {
                        // P2 bars fill right-to-left (anchored toward center timer)
                        if (red_w > 0) fill_rect(out_rgba, canvas_w, canvas_h, bar_x + 1, ry + 1, red_w, bar_h - 2, Col4{212, 48, 52, 255});
                        if (grn_w > 0) fill_rect(out_rgba, canvas_w, canvas_h, bar_x + 1, ry + 1, grn_w, bar_h - 2, Col4{76, 236, 112, 255});
                    }
                } else {
                    draw_str5(out_rgba, canvas_w, canvas_h, bar_x + 32, ry, "KO", Col4{235, 76, 76, 255});
                }
            }
        }
    }
}

} // namespace xmvsf::hal
