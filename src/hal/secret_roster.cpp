#include "xmvsf/hal/secret_roster.hpp"
#include "xmvsf/hal/xmvsf_ram_map.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <string>

namespace xmvsf::hal {

namespace {

// ============================================================================
// Verified XMVSF (Euro 961004) CPS-2 Work RAM Addresses (A5 = 0xFF8000)
// ============================================================================
constexpr u32 kAddrRoundState     = 0xFF5000u; // -$3000(A5): 0x08 = active live fighting round (not intro/KO)
constexpr u32 kAddrGameMode       = 0xFF5104u; // -$2EFC(A5): 0x00=Title/Attract, 0x04=CharSelect, 0x08=Battle
constexpr u32 kAddrActivePlayers  = 0xFF5101u; // -$2EFF(A5): bit 0=P1 joined, bit 1=P2 joined
constexpr u32 kAddrSelectSubPhase = 0xFF5144u; // $4(A6): 0=init, 2=active select loop (sub_00AC64), 4=exit
constexpr u32 kAddrSelectLoop     = 0xFF5146u; // $6(A6): 0=picking teams (sub_00ACCA), 2/4=VS transition
constexpr u32 kAddrSelectDoneMask = 0xFF5150u; // $10(A6): bit 0=P1 finished, bit 1=P2 finished

constexpr std::array<u32, 2> kAddrCursorBase = {0xFF5180u, 0xFF51A0u}; // A4 = A6+$40 (P1), A6+$60 (P2)
// Within A4: +0x03 = locked_count (0,1,2), +0x04 = state_word (0=pick1, 2=delay1, 4=pick2, 6=delay2, 8=speed), +0x0C = char_id*2

// Fighter structures (0x400 bytes each): [0]=P1 Point, [1]=P2 Point, [2]=P1 Partner, [3]=P2 Partner
constexpr std::array<u32, 4> kAddrFighterBase = {0xFF4000u, 0xFF4400u, 0xFF4800u, 0xFF4C00u};
constexpr u32 kOffPosX       = 0x000Cu; // long: 16.16 signed X position
constexpr u32 kOffAnimTimer  = 0x003Eu; // word: animation frame duration countdown (sub_001AC2)
constexpr u32 kOffHitstop    = 0x0085u; // byte: hitstop freeze timer (0 = not frozen)
constexpr u32 kOffCharId2    = 0x0052u; // word: doubled char ID (0x00..0x24)
constexpr u32 kOffHitState   = 0x00D5u; // byte: 0 = normal/moving/attacking, !=0 = hitstun/thrown/knocked down
constexpr u32 kOffFighterHp    = 0x0210u; // word: REAL current green HP (0..144)
constexpr u32 kOffSuperGauge   = 0x0212u; // word: 0x00..0x8F per level (0x90 = level up)
constexpr u32 kOffSuperLevel   = 0x0214u; // byte: 0..3
constexpr u32 kOffFighterRedHp = 0x021Au; // word: red recoverable health cap (0..144, >= $210)

// Mirror team char ID words (-$2F50(A5)..-$2F4A(A5))
constexpr std::array<u32, 4> kAddrTeamCharMirror = {0xFF50B0u, 0xFF50B4u, 0xFF50B2u, 0xFF50B6u};
// Active team HUD HP mirror (-$2FC0(A5), -$2FBC(A5))
constexpr std::array<u32, 2> kAddrTeamActiveHp   = {0xFF5040u, 0xFF5044u};

// Doubled Character IDs
constexpr u16 kCharMagneto    = 0x000Eu;
constexpr u16 kCharJuggernaut = 0x000Cu;
constexpr u16 kCharChunLi     = 0x0016u;
constexpr u16 kCharDhalsim    = 0x0018u;
constexpr u16 kCharBison      = 0x001Cu;
constexpr u16 kCharAkuma      = 0x001Eu;
constexpr u16 kCharCharlie    = 0x0020u;
constexpr u16 kCharZeroChunLi = 0x0024u;

constexpr u16 kMaxHp         = 0x0090u; // 144
constexpr u16 kSuperLevelCap = 0x0090u; // 144 points per Super stock
constexpr u8  kMaxSuperStock = 3u;

// OBJ CRAM palette slot indices (3 palettes = 48 colors per fighter: Body, Projectiles/FX, Secondary FX)
constexpr std::array<u32, 4> kFighterObjPalStart = {12u, 15u, 18u, 21u};

// ============================================================================
// Authentic MSHVSF-Inspired SHADOW (Dark Charlie) CPS-2 12-bit RGB Palettes
// ============================================================================
// Original Nash Pal+0 indices:
//   [0]=glasses glare/eyes, [1..5]=skin, [6..9]=hair+vest, [10..14]=pants/boots, [15]=transparent
constexpr std::array<u16, 16> kShadowBodyRgb12 = {
    0xFF3u, // [0]  Piercing glowing golden-white visor/eye glint
    0x336u, // [1]  Dark shadow-indigo highlight (skin/face)
    0x225u, // [2]  Mid obsidian-indigo
    0x114u, // [3]  Deep shadow skin
    0x113u, // [4]  Near-black shadow
    0x002u, // [5]  Pitch shadow outline
    0x56Bu, // [6]  Spiky stealth hair / vest bright rim (midnight cobalt)
    0x348u, // [7]  Stealth hair / vest mid
    0x225u, // [8]  Stealth hair / vest dark
    0x113u, // [9]  Stealth hair / vest deepest
    0x224u, // [10] Dark pants highlight
    0x113u, // [11] Dark pants mid
    0x112u, // [12] Dark pants shadow
    0x001u, // [13] Boots dark
    0x000u, // [14] Pure black outline
    0x000u  // [15] Transparent
};

// Original Nash Pal+1: Sonic Boom / Somersault Shell / Hyper Energy FX
// Transformed into blazing electric-blue & neon-violet Psycho Power flames!
constexpr std::array<u16, 16> kShadowFx1Rgb12 = {
    0xFFFu, 0xDDFu, 0xBAFu, 0x86Fu, 0x63Fu, 0x41Eu, 0x30Bu, 0x107u, // [0..7]  Electric violet-indigo Psycho aura
    0xFFFu, 0xBFFu, 0x7EFu, 0x3CFu, 0x19Fu, 0x06Eu, 0x03Au, 0x000u  // [8..14] Blazing cyan-blue Psycho flames
};

// Original Nash Pal+2: Secondary FX / Flash / Smoke
constexpr std::array<u16, 16> kShadowFx2Rgb12 = {
    0xFFFu, 0xCCFu, 0x9AFu, 0x68Fu, 0x45Eu, 0x23Bu, 0x118u, 0x005u,
    0xEEFu, 0xBDFu, 0x8BFu, 0x58Fu, 0x35Du, 0x23Au, 0x116u, 0x000u
};

// Helper: read/write fighter slot char ID consistently across fighter struct, mirror, and cursor
void set_player_select_char(MemoryBus& bus, int player, int pick_idx, u16 char_id2) noexcept {
    const std::size_t fslot = static_cast<std::size_t>((pick_idx == 0 ? 0 : 2) + (player & 1));
    bus.write16(kAddrFighterBase[fslot] + kOffCharId2, char_id2);
    bus.write16(kAddrTeamCharMirror[fslot], char_id2);
    bus.write16(kAddrCursorBase[static_cast<std::size_t>(player & 1)] + 0x0Cu, char_id2);
}

[[nodiscard]] u16 get_player_select_char(const MemoryBus& bus, int player, int pick_idx) noexcept {
    const std::size_t fslot = static_cast<std::size_t>((pick_idx == 0 ? 0 : 2) + (player & 1));
    return bus.read16(kAddrFighterBase[fslot] + kOffCharId2);
}

void add_super_meter(MemoryBus& bus, int team, u16 delta) noexcept {
    const u32 base = kAddrFighterBase[static_cast<std::size_t>(team & 1)];
    u8 lvl = bus.read8(base + kOffSuperLevel);
    if (lvl >= kMaxSuperStock) return;
    u16 gauge = static_cast<u16>(bus.read16(base + kOffSuperGauge) + delta);
    while (gauge >= kSuperLevelCap && lvl < kMaxSuperStock) {
        gauge = static_cast<u16>(gauge - kSuperLevelCap);
        ++lvl;
    }
    if (lvl >= kMaxSuperStock) {
        lvl = kMaxSuperStock;
        gauge = 0u;
    }
    bus.write16(base + kOffSuperGauge, gauge);
    bus.write8(base + kOffSuperLevel, lvl);
}

// ============================================================================
// Compact 5x7 Arcade Pixel Font + 2D Drawing Primitives for Select Screen OSD
// ============================================================================
struct Glyph5x7 {
    char ch;
    std::array<u8, 7> rows; // 5 bits per row, bit 4 = leftmost pixel
};

constexpr std::array<Glyph5x7, 42> kFont5x7 = {{
    {' ', {0x00,0x00,0x00,0x00,0x00,0x00,0x00}},
    {'-', {0x00,0x00,0x00,0x1F,0x00,0x00,0x00}},
    {'<', {0x02,0x04,0x08,0x10,0x08,0x04,0x02}},
    {'>', {0x08,0x04,0x02,0x01,0x02,0x04,0x08}},
    {'!', {0x04,0x04,0x04,0x04,0x04,0x00,0x04}},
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
    {'G', {0x0E,0x11,0x10,0x17,0x11,0x11,0x0F}},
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
    {'.', {0x00,0x00,0x00,0x00,0x00,0x0C,0x0C}},
}};

const std::array<u8, 7>& find_glyph5(char raw) noexcept {
    const char ch = static_cast<char>(std::toupper(static_cast<unsigned char>(raw)));
    for (const auto& g : kFont5x7) {
        if (g.ch == ch) return g.rows;
    }
    return kFont5x7[0].rows;
}

struct Color {
    u8 r, g, b, a;
};

void put_px(std::vector<u8>& buf, int w, int h, int x, int y, Color c) noexcept {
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

void fill_box(std::vector<u8>& buf, int w, int h, int x0, int y0, int rw, int rh, Color c) noexcept {
    const int x1 = std::min(w, x0 + rw);
    const int y1 = std::min(h, y0 + rh);
    for (int y = std::max(0, y0); y < y1; ++y) {
        for (int x = std::max(0, x0); x < x1; ++x) {
            put_px(buf, w, h, x, y, c);
        }
    }
}

void stroke_box(std::vector<u8>& buf, int w, int h, int x0, int y0, int rw, int rh, Color c) noexcept {
    fill_box(buf, w, h, x0, y0, rw, 1, c);
    fill_box(buf, w, h, x0, y0 + rh - 1, rw, 1, c);
    fill_box(buf, w, h, x0, y0, 1, rh, c);
    fill_box(buf, w, h, x0 + rw - 1, y0, 1, rh, c);
}

void draw_text5(
    std::vector<u8>& buf,
    int w,
    int h,
    int x,
    int y,
    const std::string& text,
    Color fg,
    bool shadow = true) noexcept {
    int cx = x;
    const Color sh{6, 8, 16, 235};
    for (char ch : text) {
        const auto& rows = find_glyph5(ch);
        for (int ry = 0; ry < 7; ++ry) {
            const u8 bits = rows[static_cast<std::size_t>(ry)];
            for (int rx = 0; rx < 5; ++rx) {
                if ((bits & (0x10u >> rx)) != 0u) {
                    if (shadow) put_px(buf, w, h, cx + rx + 1, y + ry + 1, sh);
                    put_px(buf, w, h, cx + rx, y + ry, fg);
                }
            }
        }
        cx += 6;
    }
}

// ============================================================================
// Expanded 4x5 Character Select Grid (20 Slots with Dedicated Center Column)
// ============================================================================
constexpr u32 kRomTblHudPortraits = 0x000073F6u; // sub_00532C: 3x 16x32 portrait strips per char_id2
constexpr u32 kHudPortTileBase    = 0x00015400u;
constexpr u32 kRomTblPalettes     = 0x001145A8u; // sub_009F64: 3 palettes (0x60 bytes) per char_id2

struct SelectGridCell {
    u16 char_id;     // 0x00..0x24 even; 0xFFFF = Random '?'
    SecretSlot slot; // None, Random, ZeroChunLi, Shadow, Akuma
};

constexpr std::array<std::array<SelectGridCell, 5>, 4> kSelectGrid = {{
    // Row 0 (Top): Magneto, Juggernaut, ? Random, Dhalsim, M. Bison
    {{{0x000Eu, SecretSlot::None}, {0x000Cu, SecretSlot::None}, {0xFFFFu, SecretSlot::Random},     {0x0018u, SecretSlot::None}, {0x001Cu, SecretSlot::None}}},
    // Row 1:       Sabretooth, Storm, Zero Chun-Li, Chun-Li, Zangief
    {{{0x000Au, SecretSlot::None}, {0x0004u, SecretSlot::None}, {0x0024u, SecretSlot::ZeroChunLi}, {0x0016u, SecretSlot::None}, {0x001Au, SecretSlot::None}}},
    // Row 2:       Gambit, Rogue, Shadow, Cammy, Charlie
    {{{0x0008u, SecretSlot::None}, {0x0006u, SecretSlot::None}, {0x0020u, SecretSlot::Shadow},     {0x0022u, SecretSlot::None}, {0x0020u, SecretSlot::None}}},
    // Row 3 (Bot): Wolverine, Cyclops, Akuma, Ryu, Ken
    {{{0x0000u, SecretSlot::None}, {0x0002u, SecretSlot::None}, {0x001Eu, SecretSlot::Akuma},      {0x0012u, SecretSlot::None}, {0x0014u, SecretSlot::None}}},
}};

constexpr std::array<u16, 18> kPlayableRandomPool = {
    0x0000u, 0x0002u, 0x0004u, 0x0006u, 0x0008u, 0x000Au, 0x000Cu, 0x000Eu,
    0x0012u, 0x0014u, 0x0016u, 0x0018u, 0x001Au, 0x001Cu, 0x001Eu, 0x0020u,
    0x0022u, 0x0024u
};

[[nodiscard]] bool find_grid_cell_for_char(u16 char_id2, bool prefer_shadow, u8& out_r, u8& out_c) noexcept {
    for (u8 r = 0u; r < 4u; ++r) {
        for (u8 c = 0u; c < 5u; ++c) {
            const auto& cell = kSelectGrid[r][c];
            if (cell.char_id != char_id2) continue;
            if (char_id2 == kCharCharlie && ((cell.slot == SecretSlot::Shadow) != prefer_shadow)) continue;
            out_r = r;
            out_c = c;
            return true;
        }
    }
    return false;
}

[[nodiscard]] u16 pick_deterministic_random_char(u32 seed, u16 exclude_char) noexcept {
    u32 h = seed * 2654435761u;
    h ^= (h >> 16u);
    for (std::size_t tries = 0u; tries < kPlayableRandomPool.size(); ++tries) {
        const u16 cand = kPlayableRandomPool[(static_cast<std::size_t>(h) + tries) % kPlayableRandomPool.size()];
        if (cand != exclude_char) return cand;
    }
    return 0x0000u;
}

// Unused high LUT slots in live_pal[0..255]:
//   210..228 = 19 portrait palettes (char_id2 / 2 for 0x00..0x24)
//   229      = Shadow obsidian+glowing-eye portrait palette
//   230      = 4x5 grid UI palette (backdrop, P1/P2 highlights, borders, '?' icon, 1P/2P badges)
constexpr u8 kPalGridPortBase = 210u;
constexpr u8 kPalGridShadow   = 229u;
constexpr u8 kPalGridUi       = 230u;

[[nodiscard]] inline u8 sample_obj_px(std::span<const u8> gfx, u32 tile_code, int px, int py) noexcept {
    const std::size_t off = static_cast<std::size_t>(tile_code) * 128u +
                            static_cast<std::size_t>(py) * 8u +
                            static_cast<std::size_t>(px >> 1);
    if (off >= gfx.size()) return 15u;
    const u8 packed = gfx[off];
    return (px & 1) ? static_cast<u8>((packed >> 4) & 0x0Fu) : static_cast<u8>(packed & 0x0Fu);
}

void draw_fb_glyph5x7(
    std::vector<u16>& fb, int fb_w, int fb_h,
    int x, int y, char ch, int scale, u8 pal, u8 fg_idx, u8 shadow_idx) noexcept {
    static constexpr std::array<std::pair<char, std::array<u8, 7>>, 5> kBadgeGlyphs = {{
        {'1', {0x04,0x0C,0x04,0x04,0x04,0x04,0x0E}},
        {'2', {0x0E,0x11,0x01,0x06,0x08,0x10,0x1F}},
        {'P', {0x1E,0x11,0x11,0x1E,0x10,0x10,0x10}},
        {'?', {0x0E,0x11,0x01,0x06,0x04,0x00,0x04}},
        {' ', {0x00,0x00,0x00,0x00,0x00,0x00,0x00}},
    }};
    const std::array<u8, 7>* rows = nullptr;
    for (const auto& g : kBadgeGlyphs) {
        if (g.first == ch) { rows = &g.second; break; }
    }
    if (!rows) return;
    const u16 fg_val = static_cast<u16>((static_cast<u16>(pal) << 8u) | fg_idx);
    const u16 sh_val = static_cast<u16>((static_cast<u16>(pal) << 8u) | shadow_idx);
    for (int r = 0; r < 7; ++r) {
        for (int c = 0; c < 5; ++c) {
            if (((*rows)[static_cast<std::size_t>(r)] & (1u << (4 - c))) == 0u) continue;
            for (int sy = 0; sy < scale; ++sy) {
                for (int sx = 0; sx < scale; ++sx) {
                    const int dx = x + c * scale + sx;
                    const int dy = y + r * scale + sy;
                    if (dx + 1 >= 0 && dx + 1 < fb_w && dy + 1 >= 0 && dy + 1 < fb_h) {
                        fb[static_cast<std::size_t>(dy + 1) * static_cast<std::size_t>(fb_w) + static_cast<std::size_t>(dx + 1)] = sh_val;
                    }
                    if (dx >= 0 && dx < fb_w && dy >= 0 && dy < fb_h) {
                        fb[static_cast<std::size_t>(dy) * static_cast<std::size_t>(fb_w) + static_cast<std::size_t>(dx)] = fg_val;
                    }
                }
            }
        }
    }
}

} // namespace

void SecretRoster::reset() noexcept {
    state_ = Snapshot{};
}

void SecretRoster::pre_frame(MemoryBus& bus) noexcept {
    if (!enabled_) {
        state_.in_char_select = 0u;
        state_.on_akuma_mask = 0u;
        return;
    }

    ++state_.anim_frame;

    const u16 mode = bus.read16(kAddrGameMode);
    if (mode == 0x0000u) {
        // Title / Attract / Demo mode: clear previous match's Shadow selections
        state_.hover_slot = {};
        state_.lock_flash_slot = {};
        state_.team_shadow = {};
        state_.prev_picking_first = {};
        state_.in_char_select = 0u;
        state_.on_akuma_mask = 0u;
        return;
    }

    const u16 sub_phase  = bus.read16(kAddrSelectSubPhase);
    const u16 loop_phase = bus.read16(kAddrSelectLoop);
    const bool in_select = (mode == 0x0004u && sub_phase == 0x0002u && loop_phase == 0x0000u);
    state_.in_char_select = in_select ? 1u : 0u;
    state_.on_akuma_mask = 0u;

    if (!in_select) {
        state_.hover_slot = {};
        state_.lock_flash_slot = {};
        state_.cursor_init = {};
        state_.prev_up = {};
        state_.prev_left = {};
        state_.prev_right = {};
        state_.prev_down = {};
        state_.prev_picking_first = {};
        state_.prev_state_word = {};
        return;
    }

    const u8 active_players = bus.read8(kAddrActivePlayers);
    const u8 done_mask      = bus.read8(kAddrSelectDoneMask);

    for (int p = 0; p < 2; ++p) {
        const std::size_t pi = static_cast<std::size_t>(p);
        if (state_.dup_warn_timer[pi] > 0u) --state_.dup_warn_timer[pi];

        const u8 pbit = static_cast<u8>(1u << p);
        const bool joined   = (active_players & pbit) != 0u;
        const bool finished = (done_mask & pbit) != 0u;

        if (!joined) {
            state_.hover_slot[pi] = 0u;
            state_.lock_flash_slot[pi] = 0u;
            state_.team_shadow[pi] = 0u;
            state_.cursor_init[pi] = 0u;
            state_.prev_picking_first[pi] = 0u;
            state_.prev_state_word[pi] = 0u;
            continue;
        }
        if (finished) {
            state_.hover_slot[pi] = 0u;
            continue;
        }

        const u32 cur_base     = kAddrCursorBase[pi];
        const u8  locked_count = bus.read8(cur_base + 0x03u);
        const u16 state_word   = bus.read16(cur_base + 0x04u);

        // Fresh Character Select entry for this player -> clear old team_shadow latch
        const bool picking_first = (locked_count == 0u && state_word == 0u);
        if (picking_first && state_.prev_picking_first[pi] == 0u) {
            state_.team_shadow[pi] = 0u;
            state_.lock_flash_slot[pi] = 0u;
            state_.cursor_init[pi] = 0u;
        }
        state_.prev_picking_first[pi] = picking_first ? 1u : 0u;

        // Only intercept while actively moving the cursor (state_word 0 = Char 1, 4 = Char 2/3)
        const bool actively_picking = (state_word == 0u || state_word == 4u);
        const bool just_entered_pick = actively_picking &&
            (state_.cursor_init[pi] == 0u || (state_.prev_state_word[pi] != 0u && state_.prev_state_word[pi] != 4u));
        state_.prev_state_word[pi] = static_cast<u8>(state_word & 0xFFu);

        PlayerInput& pinp = (p == 0) ? bus.input().p1 : bus.input().p2;
        const bool cur_up    = pinp.up;
        const bool cur_down  = pinp.down;
        const bool cur_left  = pinp.left;
        const bool cur_right = pinp.right;
        const bool edge_up    = cur_up && (state_.prev_up[pi] == 0u);
        const bool edge_down  = cur_down && (state_.prev_down[pi] == 0u);
        const bool edge_left  = cur_left && (state_.prev_left[pi] == 0u);
        const bool edge_right = cur_right && (state_.prev_right[pi] == 0u);
        state_.prev_up[pi]    = cur_up ? 1u : 0u;
        state_.prev_down[pi]  = cur_down ? 1u : 0u;
        state_.prev_left[pi]  = cur_left ? 1u : 0u;
        state_.prev_right[pi] = cur_right ? 1u : 0u;

        if (!actively_picking) {
            // Player is in confirm flash (state_word 2 or 6) or speed select (8)
            continue;
        }

        // Clear lock flash once cursor is moving again
        state_.lock_flash_slot[pi] = 0u;

        const int pick_idx = (locked_count == 0u) ? 0 : 1;
        const u16 cur_char = get_player_select_char(bus, p, pick_idx);
        const u16 first_char = (pick_idx == 1) ? get_player_select_char(bus, p, 0) : 0xFFFFu;

        // Sync 4x5 grid cursor to M68k's starting character on entry or after a lock-in
        if (just_entered_pick) {
            u8 sr = 3u;
            u8 sc = (p == 0) ? 0u : 3u;
            if (!find_grid_cell_for_char(cur_char, false, sr, sc)) {
                sr = 3u;
                sc = (p == 0) ? 0u : 3u;
            }
            if (pick_idx == 1 && kSelectGrid[sr][sc].char_id == first_char) {
                sc = static_cast<u8>((sc + 1u) % 5u);
            }
            state_.cursor_row[pi] = sr;
            state_.cursor_col[pi] = sc;
            state_.cursor_init[pi] = 1u;
        }

        // Mask D-pad inputs so Capcom's original 4x4 grid table never fights our 4x5 cursor!
        pinp.up = pinp.down = pinp.left = pinp.right = false;

        u8 r = state_.cursor_row[pi] % 4u;
        u8 c = state_.cursor_col[pi] % 5u;
        if (edge_left)       c = static_cast<u8>((c + 4u) % 5u);
        else if (edge_right) c = static_cast<u8>((c + 1u) % 5u);
        if (edge_up)         r = static_cast<u8>((r + 3u) % 4u);
        else if (edge_down)  r = static_cast<u8>((r + 1u) % 4u);

        state_.cursor_row[pi] = r;
        state_.cursor_col[pi] = c;

        const auto& cell = kSelectGrid[r][c];
        state_.hover_slot[pi] = static_cast<u8>(cell.slot);
        if (cell.slot == SecretSlot::Akuma) {
            state_.on_akuma_mask |= pbit;
        }

        if (cell.slot == SecretSlot::Random) {
            // Cycle deterministic random preview every 4 frames (or immediately on entry)
            if (edge_left || edge_right || edge_up || edge_down || ((state_.anim_frame & 3u) == 0u)) {
                state_.random_char[pi] = pick_deterministic_random_char(
                    state_.anim_frame + static_cast<u32>(p) * 31u + 7u, first_char);
            }
            set_player_select_char(bus, p, pick_idx, state_.random_char[pi]);
        } else {
            // Prevent picking duplicate Chun-Li/ZeroChun or Charlie/Shadow on the same team
            const bool dup_secret = (pick_idx == 1) && (
                (cell.slot == SecretSlot::ZeroChunLi && (first_char == kCharChunLi || first_char == kCharZeroChunLi)) ||
                (cell.slot == SecretSlot::Shadow && first_char == kCharCharlie) ||
                (cell.char_id == kCharChunLi && first_char == kCharZeroChunLi));
            if (dup_secret && (pinp.lp || pinp.mp || pinp.hp || pinp.lk || pinp.mk || pinp.hk)) {
                state_.dup_warn_timer[pi] = 24u;
                pinp.lp = pinp.mp = pinp.hp = pinp.lk = pinp.mk = pinp.hk = false;
            }
            set_player_select_char(bus, p, pick_idx, cell.char_id);
        }
    }
}

void SecretRoster::post_frame(MemoryBus& bus) noexcept {
    if (!enabled_) return;

    const u16 mode = bus.read16(kAddrGameMode);

    // 1. Character Select lock-in detection (did player just confirm a secret slot?)
    if (state_.in_char_select != 0u) {
        const u8 active_players = bus.read8(kAddrActivePlayers);
        for (int p = 0; p < 2; ++p) {
            const std::size_t pi = static_cast<std::size_t>(p);
            if ((active_players & (1u << p)) == 0u) continue;
            const auto slot = static_cast<SecretSlot>(state_.hover_slot[pi]);
            if (slot == SecretSlot::None) continue;

            const u16 state_word = bus.read16(kAddrCursorBase[pi] + 0x04u);
            if (state_word == 2u || state_word == 6u || state_word >= 8u) {
                // Player locked in their secret character!
                if (slot == SecretSlot::Shadow) {
                    state_.team_shadow[pi] = 1u;
                }
                state_.lock_flash_slot[pi] = static_cast<u8>(slot);
                state_.hover_slot[pi] = static_cast<u8>(SecretSlot::None);
            }
        }
        return;
    }

    // 2. Optional Combat Enhancements in Live Battle (mode == 0x0008)
    if (mode != 0x0008u || !boost_enabled_) {
        for (std::size_t i = 0; i < 4u; ++i) {
            state_.prev_hp[i] = bus.read16(kAddrFighterBase[i] + kOffFighterHp);
            state_.prev_x[i]  = static_cast<i32>(bus.read32(kAddrFighterBase[i] + kOffPosX));
        }
        state_.battle_ticks = 0u;
        return;
    }

    ++state_.battle_ticks;

    // On-screen fighter per team: the Point struct (tag-in swaps whole structs)
    const std::array<int, 2> active_slot = {ram::point_slot(0), ram::point_slot(1)};
    const bool round_live = (bus.read8(kAddrRoundState) == 0x08u);

    // 2a. Movement & Attack Speed Boost (only during live fighting, never during hitstun/freeze/intros!)
    if (round_live) {
        for (int team = 0; team < 2; ++team) {
            const std::size_t fslot = static_cast<std::size_t>(active_slot[static_cast<std::size_t>(team)]);
            const u32 fbase = kAddrFighterBase[fslot];
            const u16 cid = bus.read16(fbase + kOffCharId2);
            const bool is_shadow    = (state_.team_shadow[static_cast<std::size_t>(team)] != 0u && cid == kCharCharlie);
            const bool is_zero_chun = (cid == kCharZeroChunLi);
            if (!is_shadow && !is_zero_chun) continue;

            const u8  hit_state = bus.read8(fbase + kOffHitState);
            const u8  hitstop   = bus.read8(fbase + kOffHitstop);
            const u16 hp        = bus.read16(fbase + kOffFighterHp);
            if (hit_state != 0u || hitstop != 0u || hp == 0u) continue;

            // Horizontal movement boost (walk, dash, jump, advancing specials):
            // Shadow = +30% extra X displacement, Zero Chun-Li = +25% extra X displacement
            const i32 cur_x = static_cast<i32>(bus.read32(fbase + kOffPosX));
            const i32 dx = cur_x - state_.prev_x[fslot];
            const i32 abs_dx = (dx < 0) ? -dx : dx;
            if (state_.battle_ticks > 1u && abs_dx >= 0x00008000 && abs_dx <= 0x000C0000) {
                const i32 extra_dx = is_shadow ? ((dx * 3) / 10) : (dx / 4);
                bus.write32(fbase + kOffPosX, static_cast<u32>(cur_x + extra_dx));
            }

            // Attack & action animation speed boost via CPS-2 frame duration countdown ($3E(A6)):
            // Never decrements 1 -> 0 (preserves every active hitbox frame), only trims multi-tick waits (>= 2)!
            // Shadow = +33% faster (1 extra tick every 3 frames), Zero Chun-Li = +25% faster (every 4 frames)
            const u32 period = is_shadow ? 3u : 4u;
            if ((state_.battle_ticks % period) == 0u) {
                const u16 anim_t = bus.read16(fbase + kOffAnimTimer);
                if (anim_t >= 2u && anim_t <= 30u) {
                    bus.write16(fbase + kOffAnimTimer, static_cast<u16>(anim_t - 1u));
                }
            }
        }
    }

    // 2b. Detect real hit damage on each defender slot and apply attacker's Secret Damage & Super Boost
    for (int def_team = 0; def_team < 2; ++def_team) {
        const int atk_team = 1 - def_team;
        const int def_slot = active_slot[static_cast<std::size_t>(def_team)];
        const int atk_slot = active_slot[static_cast<std::size_t>(atk_team)];

        const u32 def_base = kAddrFighterBase[static_cast<std::size_t>(def_slot)];
        const u16 cur_hp   = bus.read16(def_base + kOffFighterHp);
        const u16 old_hp   = state_.prev_hp[static_cast<std::size_t>(def_slot)];

        // Genuine hit drop: 1..60 HP (excludes round start reset / tag-swap jumps)
        if (old_hp <= kMaxHp && cur_hp < old_hp && static_cast<u32>(old_hp - cur_hp) <= 60u) {
            const u16 delta = static_cast<u16>(old_hp - cur_hp);
            const u32 atk_base = kAddrFighterBase[static_cast<std::size_t>(atk_slot)];
            const u16 atk_char = bus.read16(atk_base + kOffCharId2);
            const bool atk_is_shadow    = (state_.team_shadow[static_cast<std::size_t>(atk_team)] != 0u && atk_char == kCharCharlie);
            const bool atk_is_zero_chun = (atk_char == kCharZeroChunLi);

            if (atk_is_shadow || atk_is_zero_chun) {
                // SHADOW:      +30% Psycho Power bonus damage, +3/+4 Super meter
                // ZERO CHUN-LI: +25% Alpha Combo bonus damage, +3 Super meter
                const u16 bonus_dmg = atk_is_shadow
                    ? static_cast<u16>(std::max<u32>(1u, (static_cast<u32>(delta) * 30u + 50u) / 100u))
                    : static_cast<u16>(std::max<u32>(1u, (static_cast<u32>(delta) * 25u + 50u) / 100u));
                const u16 new_hp = (cur_hp > bonus_dmg) ? static_cast<u16>(cur_hp - bonus_dmg) : 0u;
                bus.write16(def_base + kOffFighterHp, new_hp);

                // Also trim recoverable red-health cap ($21A) proportionally (half of bonus dmg)
                // so normal punches/kicks & specials both deal real lasting damage cleanly!
                const u16 cur_red = bus.read16(def_base + kOffFighterRedHp);
                if (cur_red > new_hp && cur_red <= kMaxHp) {
                    const u16 red_trim = static_cast<u16>(std::max<u32>(1u, bonus_dmg / 2u));
                    const u16 new_red = (cur_red > red_trim) ? std::max<u16>(new_hp, static_cast<u16>(cur_red - red_trim)) : new_hp;
                    bus.write16(def_base + kOffFighterRedHp, new_red);
                }

                // Keep team HUD active HP mirror in sync
                const u32 hud_hp_addr = kAddrTeamActiveHp[static_cast<std::size_t>(def_team)];
                const u16 hud_hp = bus.read16(hud_hp_addr);
                if (hud_hp > new_hp && hud_hp <= kMaxHp) {
                    bus.write16(hud_hp_addr, new_hp);
                }

                const u16 meter_bonus = atk_is_shadow ? ((delta >= 8u) ? 4u : 3u) : 3u;
                add_super_meter(bus, atk_team, meter_bonus);
            }
        }
    }

    // 2c. Zero Chun-Li passive bonus: faster green HP recovery toward red-health cap ($21A) when tagged out
    if (round_live && (state_.battle_ticks % 36u) == 0u) {
        for (int team = 0; team < 2; ++team) {
            const int partner_slot = ram::partner_slot(team);
            const u32 pbase = kAddrFighterBase[static_cast<std::size_t>(partner_slot)];
            if (bus.read16(pbase + kOffCharId2) == kCharZeroChunLi &&
                bus.read8(pbase + ram::kOffActive) == 0u) {
                const u16 hp     = bus.read16(pbase + kOffFighterHp);
                const u16 red_hp = bus.read16(pbase + kOffFighterRedHp);
                if (hp > 0u && hp < red_hp && red_hp <= kMaxHp) {
                    bus.write16(pbase + kOffFighterHp, static_cast<u16>(hp + 1u));
                }
            }
        }
    }

    // Update HP & X position history for next frame (captures post-boost X so velocity doesn't compound!)
    for (std::size_t i = 0; i < 4u; ++i) {
        state_.prev_hp[i] = bus.read16(kAddrFighterBase[i] + kOffFighterHp);
        state_.prev_x[i]  = static_cast<i32>(bus.read32(kAddrFighterBase[i] + kOffPosX));
    }
}

void SecretRoster::apply_palette_overrides(
    const MemoryBus& bus,
    std::span<Rgba8, kCps2PaletteColors> live_pal) const noexcept {
    if (!enabled_) return;

    const u16 mode = bus.read16(kAddrGameMode);
    if (mode == 0x0000u) return;

    const auto vram = bus.vram();
    const u32 pal_base = bus.ppu().palette_vram_offset();

    auto write_shadow_pal16 = [&](u32 pal_index, const std::array<u16, 16>& rgb12_table) noexcept {
        const u32 color_base = pal_index * 16u;
        if (color_base + 16u > live_pal.size()) return;
        for (u32 c = 0u; c < 15u; ++c) {
            const u32 vram_off = pal_base + (color_base + c) * 2u;
            u16 brightness = 0xF000u;
            if (vram_off + 1u < vram.size()) {
                const u16 orig = read_be16(vram.data() + vram_off);
                brightness = static_cast<u16>(orig & 0xF000u);
                // If the game has faded the palette completely black, keep it black
                if ((orig & 0x0FFFu) == 0u && brightness == 0u) {
                    live_pal[color_base + c] = Rgba8{0, 0, 0, 255};
                    continue;
                }
            }
            live_pal[color_base + c] = decode_cps2_color(static_cast<u16>(brightness | rgb12_table[c]), false);
        }
    };

    auto apply_shadow_fighter_slot = [&](std::size_t fslot) noexcept {
        const u32 base_pal = kFighterObjPalStart[fslot];
        write_shadow_pal16(base_pal + 0u, kShadowBodyRgb12);
        write_shadow_pal16(base_pal + 1u, kShadowFx1Rgb12);
        write_shadow_pal16(base_pal + 2u, kShadowFx2Rgb12);
    };

    // 1. Character Select & VS Screen animated preview sprite overrides (OBJ palettes 12..23 only;
    //    never touches Scroll 2 portrait grid palettes so all 17 grid portraits stay 100% authentic!)
    if (mode == 0x0004u) {
        const u16 loop_phase = bus.read16(kAddrSelectLoop);
        for (int p = 0; p < 2; ++p) {
            const std::size_t pi = static_cast<std::size_t>(p);
            const bool hovering_shadow = (static_cast<SecretSlot>(state_.hover_slot[pi]) == SecretSlot::Shadow);
            const bool flashing_shadow = (static_cast<SecretSlot>(state_.lock_flash_slot[pi]) == SecretSlot::Shadow);
            const bool vs_lead_shadow  = (loop_phase >= 2u && state_.team_shadow[pi] != 0u &&
                                          bus.read16(kAddrFighterBase[pi] + kOffCharId2) == kCharCharlie);
            if (hovering_shadow || flashing_shadow || vs_lead_shadow) {
                apply_shadow_fighter_slot(pi); // Point slot preview
                if (bus.read16(kAddrFighterBase[pi + 2u] + kOffCharId2) == kCharCharlie) {
                    apply_shadow_fighter_slot(pi + 2u); // Partner slot preview
                }
            }
        }
    }

    // 2. Live Battle & Victory Screen: follow whichever fighter slot holds Shadow (char 0x20) on each team!
    if (mode == 0x0008u || mode > 0x0008u) {
        for (std::size_t fslot = 0u; fslot < 4u; ++fslot) {
            const std::size_t team = fslot & 1u;
            if (state_.team_shadow[team] != 0u &&
                bus.read16(kAddrFighterBase[fslot] + kOffCharId2) == kCharCharlie) {
                apply_shadow_fighter_slot(fslot);
            }
        }
    }
}

std::size_t SecretRoster::get_suppress_regions(
    int canvas_w,
    std::array<ObjSuppressRegion, 2>& out) const noexcept {
    if (!enabled_ || state_.in_char_select == 0u) return 0u;

    const int ox = (canvas_w - kCps2NativeWidth) / 2;
    // Suppress ALL original 4x4 grid 1P/2P cursors (pal 27) and floating Akuma frame (pal 3)
    // so our native 4x5 trapezoid grid renders cleanly with zero duplicate cursors!
    out[0] = ObjSuppressRegion{ox + 20, 64, ox + 364, 224, 27u};
    out[1] = ObjSuppressRegion{ox + 152, 64, ox + 232, 108, 3u};
    return 2u;
}

void SecretRoster::render_native_select_slots(
    const MemoryBus& bus,
    std::span<const u8> gfx_4bpp,
    int width,
    int height,
    std::vector<u16>& fb,
    std::span<Rgba8, kCps2PaletteColors> live_pal) const noexcept {
    if (!is_secret_row_visible() || gfx_4bpp.empty()) return;
    if (fb.size() < static_cast<std::size_t>(width) * static_cast<std::size_t>(height)) return;

    const int ox = (width - kCps2NativeWidth) / 2;

    // 1. Populate UI palette (live_pal[kPalGridUi]): classic XMVSF trapezoid colors + P1/P2 badges + '?'
    constexpr std::array<Rgba8, 16> kUiColors = {{
        Rgba8{ 68,  16, 196, 255}, // 0: Classic XMVSF deep royal purple cell fill
        Rgba8{ 92,  32, 228, 255}, // 1: Classic XMVSF upper gradient purple
        Rgba8{ 36, 224,  72, 255}, // 2: P1 hover vibrant arcade green
        Rgba8{255, 224,  32, 255}, // 3: P2 hover vibrant arcade gold-yellow
        Rgba8{ 64, 232, 255, 255}, // 4: Both P1+P2 hover electric cyan
        Rgba8{152, 224, 255, 255}, // 5: Inner grid bevel ice-blue
        Rgba8{240, 248, 255, 255}, // 6: Outer trapezoid bright white-blue border
        Rgba8{ 16,   8,  48, 255}, // 7: Dark shadow / outline
        Rgba8{ 32,  96, 255, 255}, // 8: 1P badge vivid blue
        Rgba8{232,  36, 148, 255}, // 9: 2P badge vivid magenta-pink
        Rgba8{255, 212,  36, 255}, // 10: Random '?' golden yellow
        Rgba8{255, 136,  16, 255}, // 11: Random '?' orange shade
        Rgba8{ 24,  12,  68, 255}, // 12: Shadow cell dark obsidian-violet fill
        Rgba8{ 32,  48, 168, 255}, // 13: Zero Chun-Li cell SFA sapphire fill
        Rgba8{144,  24,  24, 255}, // 14: Akuma cell dark crimson fill
        Rgba8{  0,   0,   0,   0}  // 15: Transparent
    }};
    for (std::size_t c = 0u; c < 16u; ++c) {
        live_pal[static_cast<std::size_t>(kPalGridUi) * 16u + c] = kUiColors[c];
    }

    // 2. Populate per-character portrait palettes directly from ROM kRomTblPalettes (live_pal[210..228])
    for (u16 cid = 0u; cid <= 0x0024u; cid = static_cast<u16>(cid + 2u)) {
        const u8 pal_slot = static_cast<u8>(kPalGridPortBase + (cid >> 1u));
        const std::size_t dst_off = static_cast<std::size_t>(pal_slot) * 16u;
        const u32 pal_base = bus.read32(kRomTblPalettes + static_cast<u32>(cid) * 2u);
        const bool valid_rom = (pal_base != 0u && pal_base < 0x3F0000u);
        for (u32 c = 0u; c < 16u; ++c) {
            if (c == 15u) {
                live_pal[dst_off + c] = Rgba8{0, 0, 0, 0};
                continue;
            }
            Rgba8 col{};
            if (valid_rom) {
                const u16 word = bus.read16(pal_base + c * 2u);
                col = decode_cps2_color(static_cast<u16>(0xF000u | (word & 0x0FFFu)), false);
            } else {
                const u8 v = static_cast<u8>(32u + c * 14u);
                col = Rgba8{v, v, v, 255};
            }
            if (cid == kCharZeroChunLi && col.b > col.r + 24 && col.b > col.g) {
                col.b = static_cast<u8>(std::min(255, static_cast<int>(col.b) + 32));
                col.g = static_cast<u8>(std::min(255, static_cast<int>(col.g) + 18));
            }
            live_pal[dst_off + c] = col;
        }
    }

    // 3. Populate Shadow portrait palette (live_pal[kPalGridShadow]): obsidian + pulsing glowing eyes!
    const bool eye_pulse = ((state_.anim_frame / 8u) & 1u) != 0u;
    const std::size_t charlie_pal_off = static_cast<std::size_t>(kPalGridPortBase + (kCharCharlie >> 1u)) * 16u;
    const std::size_t shadow_pal_off  = static_cast<std::size_t>(kPalGridShadow) * 16u;
    for (u32 c = 0u; c < 16u; ++c) {
        if (c == 15u) {
            live_pal[shadow_pal_off + c] = Rgba8{0, 0, 0, 0};
            continue;
        }
        const Rgba8 src = live_pal[charlie_pal_off + c];
        const int lum = (static_cast<int>(src.r) * 77 + static_cast<int>(src.g) * 150 + static_cast<int>(src.b) * 29) >> 8;
        if (src.r >= 210u && src.g >= 210u && src.b >= 190u) {
            live_pal[shadow_pal_off + c] = eye_pulse ? Rgba8{255, 240, 72, 255} : Rgba8{255, 96, 48, 255};
        } else if (lum >= 150) {
            live_pal[shadow_pal_off + c] = Rgba8{
                static_cast<u8>(lum / 5),
                static_cast<u8>(lum / 4),
                static_cast<u8>(std::min(255, (lum * 3) / 5 + 16)),
                255
            };
        } else {
            live_pal[shadow_pal_off + c] = Rgba8{
                static_cast<u8>(lum / 6),
                static_cast<u8>(lum / 6),
                static_cast<u8>(std::min(255, (lum / 3) + 18)),
                255
            };
        }
    }

    // 4. Trapezoid 4x5 geometry (matches original XMVSF vertical band Y=104..212, centered in 4:3 & Widescreen)
    constexpr int kTopY    = 104;
    constexpr int kBotY    = 212;
    constexpr int kTotalH  = kBotY - kTopY; // 108 px -> 4 rows of 27 px
    constexpr int kRowH    = kTotalH / 4;   // 27 px
    const int kTopLeft  = ox + 92;
    const int kTopRight = ox + 292; // 200 px top width (40 px/col)
    const int kBotLeft  = ox + 34;
    const int kBotRight = ox + 350; // 316 px bottom width (~63 px/col)

    auto row_left_x = [&](int y) noexcept -> int {
        const int dy = std::clamp(y - kTopY, 0, kTotalH);
        return kTopLeft + ((kBotLeft - kTopLeft) * dy) / kTotalH;
    };
    auto row_right_x = [&](int y) noexcept -> int {
        const int dy = std::clamp(y - kTopY, 0, kTotalH);
        return kTopRight + ((kBotRight - kTopRight) * dy) / kTotalH;
    };
    auto cell_edge_x = [&](int y, int col_idx) noexcept -> int {
        const int lx = row_left_x(y);
        const int rx = row_right_x(y);
        return lx + ((rx - lx) * col_idx) / 5;
    };

    const u8 active_players = bus.read8(kAddrActivePlayers);
    const u8 done_mask      = bus.read8(kAddrSelectDoneMask);
    const bool p1_active = ((active_players & 1u) != 0u) && ((done_mask & 1u) == 0u);
    const bool p2_active = ((active_players & 2u) != 0u) && ((done_mask & 2u) == 0u);

    const auto put_ui = [&](int x, int y, u8 cidx) noexcept {
        if (x < 0 || x >= width || y < 0 || y >= height) return;
        fb[static_cast<std::size_t>(y) * static_cast<std::size_t>(width) + static_cast<std::size_t>(x)] =
            static_cast<u16>((static_cast<u16>(kPalGridUi) << 8u) | cidx);
    };

    // 5. Draw all 20 cells (fill + clipped native 48x32 ROM portrait + slanted borders)
    for (int r = 0; r < 4; ++r) {
        const int ry0 = kTopY + r * kRowH;
        const int ry1 = (r == 3) ? kBotY : (ry0 + kRowH);
        for (int c = 0; c < 5; ++c) {
            const auto& cell = kSelectGrid[static_cast<std::size_t>(r)][static_cast<std::size_t>(c)];
            const bool p1_here = p1_active && (state_.cursor_row[0] == static_cast<u8>(r)) && (state_.cursor_col[0] == static_cast<u8>(c));
            const bool p2_here = p2_active && (state_.cursor_row[1] == static_cast<u8>(r)) && (state_.cursor_col[1] == static_cast<u8>(c));

            u8 bg_idx = 0u;
            if (p1_here && p2_here)                   bg_idx = 4u;
            else if (p1_here)                         bg_idx = 2u;
            else if (p2_here)                         bg_idx = 3u;
            else if (cell.slot == SecretSlot::Shadow) bg_idx = 12u;
            else if (cell.slot == SecretSlot::ZeroChunLi) bg_idx = 13u;
            else if (cell.slot == SecretSlot::Akuma)  bg_idx = 14u;

            // Resolve 3x2 ROM portrait tiles (48x32) for non-Random cells
            std::array<u32, 3> strip_tiles{};
            u8 port_pal = kPalGridPortBase;
            bool has_portrait = false;
            if (!(cell.slot == SecretSlot::Random) && cell.char_id <= 0x0024u) {
                // Exact sub_00532C stride: char_id2 << 3 (16 bytes per character entry)
                const u32 tbl_addr = kRomTblHudPortraits + (static_cast<u32>(cell.char_id) << 3u);
                for (std::size_t s = 0u; s < 3u; ++s) {
                    strip_tiles[s] = kHudPortTileBase + static_cast<u32>(bus.read16(tbl_addr + static_cast<u32>(s) * 2u));
                }
                port_pal = (cell.slot == SecretSlot::Shadow)
                    ? kPalGridShadow
                    : static_cast<u8>(kPalGridPortBase + (cell.char_id >> 1u));
                has_portrait = true;
            }

            // Center portrait horizontally inside the cell's midpoint width
            const int mid_y = (ry0 + ry1) / 2;
            const int mid_x0 = cell_edge_x(mid_y, c);
            const int mid_x1 = cell_edge_x(mid_y, c + 1);
            const int mid_cx = (mid_x0 + mid_x1) / 2;
            const int port_w = std::max(32, mid_x1 - mid_x0 - 4);
            const int port_left = mid_cx - (port_w / 2);
            const bool flip_h = (c >= 3); // Street Fighter side faces left toward center, matching Capcom arcade!

            for (int y = ry0; y < ry1; ++y) {
                const int x0 = cell_edge_x(y, c);
                const int x1 = cell_edge_x(y, c + 1);
                const bool is_top_border = (y < ry0 + 2);
                const bool is_bot_border = (r == 3 && y >= ry1 - 2);
                const u8 fill_c = (bg_idx == 0u && y < ry0 + 10) ? 1u : bg_idx;

                for (int x = x0; x < x1; ++x) {
                    if (x < 0 || x >= width || y < 0 || y >= height) continue;
                    const bool is_left_border  = (x < x0 + 2);
                    const bool is_right_border = (c == 4 && x >= x1 - 2);
                    if (is_top_border || is_bot_border || is_left_border || is_right_border) {
                        const bool outer = (r == 0 && is_top_border) || is_bot_border ||
                                           (c == 0 && is_left_border) || is_right_border;
                        put_ui(x, y, outer ? 6u : 5u);
                        continue;
                    }
                    put_ui(x, y, fill_c);

                    if (has_portrait) {
                        const int rel_x = x - port_left;
                        if (rel_x >= 0 && rel_x < port_w) {
                            const int sx_raw = std::min(47, (rel_x * 48) / port_w);
                            const int sx = flip_h ? (47 - sx_raw) : sx_raw;
                            const int sy = std::min(31, ((y - (ry0 + 2)) * 31) / std::max(1, (ry1 - ry0 - 3)));
                            const int strip = sx / 16;
                            const u32 tcode = strip_tiles[static_cast<std::size_t>(strip)] +
                                              static_cast<u32>((sy >= 16) ? 0x10u : 0u);
                            const u8 px = sample_obj_px(gfx_4bpp, tcode, sx & 15, sy & 15);
                            if (px != 15u) {
                                fb[static_cast<std::size_t>(y) * static_cast<std::size_t>(width) + static_cast<std::size_t>(x)] =
                                    static_cast<u16>((static_cast<u16>(port_pal) << 8u) | px);
                            }
                        }
                    }
                }
            }

            // Draw bold arcade '?' icon inside Random cell (Row 0 Col 2)
            if (cell.slot == SecretSlot::Random) {
                draw_fb_glyph5x7(fb, width, height, mid_cx - 5, ry0 + 6, '?', 2, kPalGridUi, 10u, 7u);
            }

            // Draw crisp 1P / 2P cursor badges inside active cell corners
            if (p1_here) {
                const int bx = cell_edge_x(ry1 - 9, c) + 4;
                const int by = ry1 - 10;
                draw_fb_glyph5x7(fb, width, height, bx,     by, '1', 1, kPalGridUi, 8u, 6u);
                draw_fb_glyph5x7(fb, width, height, bx + 6, by, 'P', 1, kPalGridUi, 8u, 6u);
            }
            if (p2_here) {
                const int bx = cell_edge_x(ry1 - 9, c + 1) - 16;
                const int by = ry1 - 10;
                draw_fb_glyph5x7(fb, width, height, bx,     by, '2', 1, kPalGridUi, 9u, 6u);
                draw_fb_glyph5x7(fb, width, height, bx + 6, by, 'P', 1, kPalGridUi, 9u, 6u);
            }
        }
    }
}

bool SecretRoster::needs_overlay() const noexcept {
    if (!enabled_ || state_.in_char_select == 0u) return false;
    auto wants_plate = [](u8 s) noexcept {
        const auto sl = static_cast<SecretSlot>(s);
        return sl == SecretSlot::ZeroChunLi || sl == SecretSlot::Shadow || sl == SecretSlot::Random;
    };
    return wants_plate(state_.hover_slot[0]) || wants_plate(state_.hover_slot[1]) ||
           wants_plate(state_.lock_flash_slot[0]) || wants_plate(state_.lock_flash_slot[1]);
}

void SecretRoster::render_overlay_rgba(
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

    const int ox = (canvas_w - kCps2NativeWidth) / 2;
    const u8 active_players = bus.read8(kAddrActivePlayers);

    for (int p = 0; p < 2; ++p) {
        if ((active_players & (1u << p)) == 0u) continue;
        const std::size_t pi = static_cast<std::size_t>(p);
        const auto hs = static_cast<SecretSlot>(state_.hover_slot[pi]);
        const auto ls = static_cast<SecretSlot>(state_.lock_flash_slot[pi]);
        const SecretSlot show = (hs == SecretSlot::Shadow || hs == SecretSlot::ZeroChunLi || hs == SecretSlot::Random) ? hs : ls;
        const int base_x = (p == 0) ? (ox + 14) : (ox + 298);
        if (show == SecretSlot::Shadow) {
            fill_box(out_rgba, canvas_w, canvas_h, base_x + 2, 144, 68, 12, Color{10, 8, 28, 240});
            stroke_box(out_rgba, canvas_w, canvas_h, base_x + 2, 144, 68, 12, Color{108, 212, 255, 255});
            draw_text5(out_rgba, canvas_w, canvas_h, base_x + 18, 147, "SHADOW", Color{176, 196, 255, 255});
        } else if (show == SecretSlot::ZeroChunLi) {
            fill_box(out_rgba, canvas_w, canvas_h, base_x, 144, 72, 12, Color{10, 22, 54, 240});
            stroke_box(out_rgba, canvas_w, canvas_h, base_x, 144, 72, 12, Color{120, 236, 255, 255});
            draw_text5(out_rgba, canvas_w, canvas_h, base_x + 6, 147, "ZERO CHUN", Color{140, 244, 255, 255});
        } else if (show == SecretSlot::Random) {
            fill_box(out_rgba, canvas_w, canvas_h, base_x + 2, 144, 68, 12, Color{40, 24, 6, 240});
            stroke_box(out_rgba, canvas_w, canvas_h, base_x + 2, 144, 68, 12, Color{255, 212, 36, 255});
            draw_text5(out_rgba, canvas_w, canvas_h, base_x + 18, 147, "RANDOM", Color{255, 236, 120, 255});
        }
    }
}

} // namespace xmvsf::hal
