#include "xmvsf/hal/secret_roster.hpp"
#include "xmvsf/hal/arcade_text.hpp"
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

// Official Capcom Character Select portrait sprite specs (100% verified from ROM table
// @ 0x2A355C..0x2A35EA and exact relative (dx, dy) table @ 0x2BD510..0x2BD577):
// Uses live select-screen palettes (live_pal[4..26]) and official 1P/2P cursor sprites (pal 27)!
struct PortraitPiece {
    u32 code = 0u;
    u8  nx   = 0u;
    u8  ny   = 0u;
    i8  dx   = 0;
    i8  dy   = 0;
};

struct SelectPortraitSpec {
    u32 main_code;
    u8  nx;
    u8  ny;
    u8  pal;
    PortraitPiece ex1{};
    PortraitPiece ex2{};
    i8  nudge_x   = 0;    // Horizontal framing tweak inside slanted trapezoid cell
    i8  nudge_y   = 0;    // Vertical framing tweak (negative = shift face upward cleanly)
    u8  width_pct = 100u; // Horizontal width multiplier % (100 = 1:1 aspect ratio)
};

[[nodiscard]] SelectPortraitSpec select_portrait_for(u16 char_id) noexcept {
    switch (char_id) {
        case 0x000Eu: return {0x1BA74u, 3u, 2u, 22u, {0x1B984u, 1u, 1u, -16,  16}, {}, -5,  0,  86u}; // Magneto + left hand (fit full face inside Col 0)
        case 0x000Cu: return {0x1BA77u, 4u, 2u, 23u, {}, {},                            0,  0, 100u}; // Juggernaut
        case 0x0018u: return {0x1BA15u, 2u, 2u, 24u, {0x1B98Fu, 1u, 1u,  32,   0}, {},  0,  0,  86u}; // Dhalsim + right shoulder (fit elbow cleanly inside Col 3)
        case 0x001Cu: return {0x1BA7Bu, 2u, 2u, 25u, {0x1B99Fu, 1u, 1u,  32,  16}, {},  5,  0,  86u}; // M. Bison + right cape (fit full face inside Col 4)
        case 0x000Au: return {0x1BA54u, 4u, 2u, 18u, {}, {},                            0,  0, 100u}; // Sabretooth
        case 0x0004u: return {0x1BA58u, 4u, 2u, 19u, {}, {},                            0,  0, 100u}; // Storm
        case 0x0024u: return {0x1BA5Cu, 3u, 2u, 20u, {}, {},                            0,  0, 100u}; // Zero Chun-Li
        case 0x0016u: return {0x1BA5Cu, 3u, 2u, 20u, {}, {},                            0,  0, 100u}; // Chun-Li
        case 0x001Au: return {0x1BA70u, 4u, 2u, 21u, {}, {},                            0,  0, 100u}; // Zangief
        case 0x0008u: return {0x1BA30u, 3u, 2u,  8u, {0x1B965u, 1u, 1u, -16,  16}, {}, -1,  0,  84u}; // Gambit + left coat (fit full collar & staff inside Col 0)
        case 0x0006u: return {0x1BA33u, 4u, 2u,  9u, {0x1B97Fu, 1u, 1u, -16,  16}, {},  0,  0, 100u}; // Rogue + left hand
        case 0x0022u: return {0x1BA37u, 3u, 2u, 10u, {}, {},                            0,  0, 100u}; // Cammy
        case 0x0020u: return {0x1BA50u, 4u, 2u, 11u, {0x1B983u, 1u, 1u,  64,  16}, {},  3,  0,  90u}; // Charlie / Shadow + right collar (full hair spike intact!)
        case 0x0000u: return {0x1BA07u, 4u, 3u,  4u, {0x1B928u, 1u, 1u,  64,   0}, {0x1B946u, 1u, 1u, 64, 32}, 0, 0, 100u}; // Wolverine
        case 0x0002u: return {0x1BA0Bu, 4u, 2u,  5u, {0x1B9CAu, 3u, 1u,   0, -16}, {},  0,  0, 100u}; // Cyclops (exact dx=0, dy=-16!)
        case 0x001Eu: return {0x1BA7Du, 3u, 2u, 26u, {}, {},                            0,  0, 124u}; // Akuma (wider fill for bottom-center slot)
        case 0x0012u: return {0x1BA10u, 5u, 2u,  6u, {0x1B9F7u, 3u, 1u,  16, -16}, {},  0,  0, 100u}; // Ryu (exact dx=+16, dy=-16!)
        case 0x0014u: return {0x1BA2Bu, 5u, 3u,  7u, {}, {},                           +4,  0, 104u}; // Ken (arm visible & flush with bottom-right diagonal border)
        default:      return {0u,       0u, 0u,  0u, {}, {},                            0,  0, 100u};
    }
}

constexpr u32 kSprCursor1P = 0x1BB9Au; // 3x2 official Capcom 1P cursor badge (pal 27)
constexpr u32 kSprCursor2P = 0x1BB9Du; // 3x2 official Capcom 2P cursor badge (pal 27)

// Unused high LUT slots in live_pal[0..255]:
//   228 = Zero Chun-Li SFA sapphire-boosted select portrait palette
//   229 = Shadow obsidian+glowing-eye select portrait palette
//   230 = 4x5 grid UI palette (P1/P2 highlights, borders, Spec 022 GoldFire '?' icon)
//   231 = 4x5 grid cell background smooth 15-step Cosmic Sapphire gradient
constexpr u8 kPalGridZeroChun = 228u;
constexpr u8 kPalGridShadow   = 229u;
constexpr u8 kPalGridUi       = 230u;
constexpr u8 kPalGridBg       = 231u;

[[nodiscard]] inline u8 sample_obj_px(std::span<const u8> gfx, u32 tile_code, int px, int py) noexcept {
    const std::size_t off = static_cast<std::size_t>(tile_code) * 128u +
                            static_cast<std::size_t>(py) * 8u +
                            static_cast<std::size_t>(px >> 1);
    if (off >= gfx.size()) return 15u;
    const u8 packed = gfx[off];
    return (px & 1) ? static_cast<u8>((packed >> 4) & 0x0Fu) : static_cast<u8>(packed & 0x0Fu);
}

// Render Spec 022 XMVSF italic bold GoldFire '?' directly into the CPS-2 indexed framebuffer
// using the canonical 7x9 arcade glyph from include/xmvsf/hal/arcade_text.hpp!
void draw_fb_arcade_question(
    std::vector<u16>& fb, int fb_w, int fb_h,
    int x0, int y0, int ry0, int cell_bot, u8 pal) noexcept {
    const auto* gl = detail::find_arcade_glyph('?');
    if (!gl) return;
    constexpr int kGlyphW = 7;
    constexpr int kGlyphH = 9;
    constexpr int s = 2;

    auto put = [&](int x, int y, u8 cidx) noexcept {
        if (x < 0 || x >= fb_w || y < ry0 + 2 || y >= cell_bot || y < 0 || y >= fb_h) return;
        fb[static_cast<std::size_t>(y) * static_cast<std::size_t>(fb_w) + static_cast<std::size_t>(x)] =
            static_cast<u16>((static_cast<u16>(pal) << 8u) | cidx);
    };

    // Pass 1: 3D drop shadow + thick black arcade outline (cidx 7)
    for (int gy = 0; gy < kGlyphH; ++gy) {
        const int slant = (kGlyphH - 1 - gy) / 2;
        for (int gx = 0; gx < kGlyphW; ++gx) {
            if (((gl->rows[static_cast<std::size_t>(gy)] >> (6 - gx)) & 1u) == 0u) continue;
            const int px0 = x0 + gx * s + slant;
            const int py0 = y0 + gy * s;
            for (int dy = 0; dy < s; ++dy) {
                for (int dx = 0; dx < s; ++dx) {
                    put(px0 + dx + 2, py0 + dy + 2, 7u);
                }
            }
            for (int oy = -1; oy <= s; ++oy) {
                for (int ox = -1; ox <= s; ++ox) {
                    put(px0 + ox, py0 + oy, 7u);
                }
            }
        }
    }

    // Pass 2: Spec 022 GoldFire 4-band vertical metallic gradient (10 -> 11 -> 13 -> 14)
    for (int gy = 0; gy < kGlyphH; ++gy) {
        const int slant = (kGlyphH - 1 - gy) / 2;
        for (int gx = 0; gx < kGlyphW; ++gx) {
            if (((gl->rows[static_cast<std::size_t>(gy)] >> (6 - gx)) & 1u) == 0u) continue;
            const int px0 = x0 + gx * s + slant;
            const int py0 = y0 + gy * s;
            for (int dy = 0; dy < s; ++dy) {
                const int row18 = gy * s + dy; // 0..17
                u8 cidx = 14u;
                if (row18 <= 3)       cidx = 10u; // White-yellow highlight
                else if (row18 <= 8)  cidx = 11u; // Vibrant Gold
                else if (row18 <= 13) cidx = 13u; // Flame Orange
                else                  cidx = 14u; // Ruby Red
                for (int dx = 0; dx < s; ++dx) {
                    put(px0 + dx, py0 + dy, cidx);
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

    last_cursor_move_mask_ = 0u;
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
    // Cover both fade-in (sub_phase == 0) and active pick (sub_phase == 2) so the 4x5 grid
    // appears from Frame 0 with zero flash of the original 4x4 grid!
    const bool show_select = (mode == 0x0004u && (sub_phase == 0x0000u || sub_phase == 0x0002u) && loop_phase == 0x0000u);
    const bool in_select   = (mode == 0x0004u && sub_phase == 0x0002u && loop_phase == 0x0000u);
    state_.in_char_select = show_select ? 1u : 0u;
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

        const u8 prev_r = state_.cursor_row[pi] % 4u;
        const u8 prev_c = state_.cursor_col[pi] % 5u;
        u8 r = prev_r;
        u8 c = prev_c;
        if (edge_left)       c = static_cast<u8>((c + 4u) % 5u);
        else if (edge_right) c = static_cast<u8>((c + 1u) % 5u);
        if (edge_up)         r = static_cast<u8>((r + 3u) % 4u);
        else if (edge_down)  r = static_cast<u8>((r + 1u) % 4u);

        if (r != prev_r || c != prev_c) {
            last_cursor_move_mask_ |= pbit;
        }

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

    const u16 mode       = bus.read16(kAddrGameMode);
    const u16 sub_phase  = bus.read16(kAddrSelectSubPhase);
    const u16 loop_phase = bus.read16(kAddrSelectLoop);
    // Refresh visibility immediately after M68k step_frame() so the very first frame of
    // Character Select renders the 4x5 grid with zero 1-frame flash of the original 4x4 grid!
    if (mode == 0x0004u && (sub_phase == 0x0000u || sub_phase == 0x0002u) && loop_phase == 0x0000u) {
        state_.in_char_select = 1u;
    } else if (mode != 0x0004u || loop_phase != 0x0000u) {
        state_.in_char_select = 0u;
    }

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
                if (loop_phase == 0u) {
                    const u16 c0 = bus.read16(kAddrFighterBase[pi] + kOffCharId2);
                    const u8 locked_count = bus.read8(kAddrCursorBase[pi] + 0x03u);
                    if (locked_count == 0u) {
                        write_shadow_pal16(kFighterObjPalStart[pi], kShadowBodyRgb12);
                    } else {
                        if (c0 == kCharCharlie && state_.team_shadow[pi] != 0u) {
                            write_shadow_pal16(kFighterObjPalStart[pi], kShadowBodyRgb12);
                        }
                        const u32 pal1 = kFighterObjPalStart[pi] + ((c0 == 0x0000u) ? 2u : 1u);
                        write_shadow_pal16(pal1, kShadowBodyRgb12);
                    }
                } else {
                    apply_shadow_fighter_slot(pi); // Point slot preview
                    if (bus.read16(kAddrFighterBase[pi + 2u] + kOffCharId2) == kCharCharlie) {
                        apply_shadow_fighter_slot(pi + 2u); // Partner slot preview
                    }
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
    // Suppress ALL original 4x4 grid 1P/2P cursors (pal 27) and the floating Akuma box+portrait
    // above the top row (pal 3 + pal 26 via 0xFE mask) so Akuma never duplicates above '?'!
    out[0] = ObjSuppressRegion{ox + 20, 64, ox + 364, 224, 27u};
    out[1] = ObjSuppressRegion{ox + 152, 64, ox + 232, 102, 0xFEu};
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

    // Sample live CPS-2 fade brightness from select-screen portrait palette 4 (Wolverine)
    // so our 4x5 grid fades in seamlessly on Frame 0 (zero pop-in over black transition!).
    int fade_num = 0;
    const auto vram = bus.vram();
    const u32 pal_base = bus.ppu().palette_vram_offset();
    for (u32 c = 0u; c < 15u; ++c) {
        const Rgba8& col = live_pal[4u * 16u + c];
        if (col.r != 0u || col.g != 0u || col.b != 0u) {
            const u32 voff = pal_base + (4u * 16u + c) * 2u;
            if (voff + 1u < vram.size()) {
                const u16 raw = static_cast<u16>((static_cast<u16>(vram[voff]) << 8u) | vram[voff + 1u]);
                const int bri = static_cast<int>((raw >> 12u) & 0x0Fu);
                if (bri > fade_num) fade_num = bri;
            } else {
                fade_num = 15;
            }
        }
    }
    if (fade_num == 0) {
        // Select screen palettes are still completely faded out / not yet loaded
        return;
    }

    // 1. Populate UI palette (live_pal[kPalGridUi]): authentic unified XMVSF purple + P1/P2 glow + '?'
    //    modulated by live CPS-2 fade brightness (0..15) so fade-in is 100% seamless!
    constexpr std::array<Rgba8, 16> kUiColors = {{
        Rgba8{ 68,  12, 208, 255}, // 0: Authentic XMVSF unified royal purple cell fill
        Rgba8{ 84,  24, 228, 255}, // 1: Authentic XMVSF subtle upper highlight purple
        Rgba8{240, 255, 244, 255}, // 2: P1 hover bright arcade white-mint flash (matches ref!)
        Rgba8{255, 228,  24, 255}, // 3: P2 hover vibrant arcade gold-yellow (matches ref!)
        Rgba8{120, 244, 255, 255}, // 4: Both P1+P2 hover electric cyan
        Rgba8{136, 212, 255, 255}, // 5: Inner grid divider ice-blue
        Rgba8{236, 248, 255, 255}, // 6: Outer trapezoid bright white-cyan border
        Rgba8{  8,   8,  16, 255}, // 7: Spec 022 thick black arcade outline & 3D shadow
        Rgba8{ 32,  96, 255, 255}, // 8: P1 accent blue
        Rgba8{232,  36, 148, 255}, // 9: P2 accent magenta
        Rgba8{255, 255, 220, 255}, // 10: Spec 022 GoldFire Band 0 (White-yellow highlight)
        Rgba8{255, 224,  48, 255}, // 11: Spec 022 GoldFire Band 1 (Vibrant Gold)
        Rgba8{ 42,  10, 128, 255}, // 12: Shadow cell subtle deeper purple for obsidian contrast
        Rgba8{255, 145,  20, 255}, // 13: Spec 022 GoldFire Band 2 (Flame Orange)
        Rgba8{215,  56,  18, 255}, // 14: Spec 022 GoldFire Band 3 (Ruby Red)
        Rgba8{  0,   0,   0,   0}  // 15: Transparent
    }};
    for (std::size_t c = 0u; c < 16u; ++c) {
        Rgba8 col = kUiColors[c];
        if (c < 15u && fade_num < 15) {
            col.r = static_cast<u8>((static_cast<int>(col.r) * fade_num) / 15);
            col.g = static_cast<u8>((static_cast<int>(col.g) * fade_num) / 15);
            col.b = static_cast<u8>((static_cast<int>(col.b) * fade_num) / 15);
        }
        live_pal[static_cast<std::size_t>(kPalGridUi) * 16u + c] = col;
    }

    // 1b. Populate smooth 15-step Cosmic Sapphire vertical gradient (live_pal[kPalGridBg]):
    //     Top (#1E54C8) -> Mid (#24249E) -> Bottom (#160B52), modulated by live fade_num!
    for (int i = 0; i < 15; ++i) {
        int r = 0, g = 0, b = 0;
        if (i <= 7) {
            r = 30 + ((36 - 30) * i) / 7;
            g = 84 + ((36 - 84) * i) / 7;
            b = 200 + ((158 - 200) * i) / 7;
        } else {
            const int t = i - 7;
            r = 36 + ((22 - 36) * t) / 7;
            g = 36 + ((11 - 36) * t) / 7;
            b = 158 + ((82 - 158) * t) / 7;
        }
        if (fade_num < 15) {
            r = (r * fade_num) / 15;
            g = (g * fade_num) / 15;
            b = (b * fade_num) / 15;
        }
        live_pal[static_cast<std::size_t>(kPalGridBg) * 16u + static_cast<std::size_t>(i)] =
            Rgba8{static_cast<u8>(r), static_cast<u8>(g), static_cast<u8>(b), 255u};
    }
    live_pal[static_cast<std::size_t>(kPalGridBg) * 16u + 15u] = Rgba8{0, 0, 0, 0};

    // 2. Zero Chun-Li portrait palette (live_pal[kPalGridZeroChun]): cloned from live Chun-Li (pal 20)
    //    with distinct SFA royal-blue/gold pop!
    for (u32 c = 0u; c < 16u; ++c) {
        Rgba8 col = live_pal[20u * 16u + c];
        if (c < 15u && col.b > col.r + 24 && col.b > col.g) {
            col.b = static_cast<u8>(std::min(255, static_cast<int>(col.b) + 32));
            col.g = static_cast<u8>(std::min(255, static_cast<int>(col.g) + 18));
        }
        live_pal[static_cast<std::size_t>(kPalGridZeroChun) * 16u + c] = col;
    }

    // 3. Shadow portrait palette (live_pal[kPalGridShadow]): cloned from live Charlie (pal 11)
    //    -> MSHVSF obsidian silhouette + pulsing glowing visor eyes!
    const bool eye_pulse = ((state_.anim_frame / 8u) & 1u) != 0u;
    const std::size_t shadow_pal_off = static_cast<std::size_t>(kPalGridShadow) * 16u;
    for (u32 c = 0u; c < 16u; ++c) {
        if (c == 15u) {
            live_pal[shadow_pal_off + c] = Rgba8{0, 0, 0, 0};
            continue;
        }
        const Rgba8 src = live_pal[11u * 16u + c];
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

    // 4. Authentic 3D-perspective 4x5 trapezoid geometry (covers 100% of original 4x4 grid Y=99..216!)
    constexpr std::array<int, 5> kRowY = {99, 122, 148, 179, 216};
    constexpr int kTopY   = kRowY[0];
    constexpr int kBotY   = kRowY[4];
    constexpr int kTotalH = kBotY - kTopY; // 117 px
    const int kTopLeft  = ox + 88;
    const int kTopRight = ox + 296; // 208 px top width (~42 px/col)
    const int kBotLeft  = ox + 28;
    const int kBotRight = ox + 356; // 328 px bottom width (~66 px/col)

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

    // Helper: sample a pixel from a composite Capcom select-screen portrait (main + up to 2 extra pieces)
    auto sample_piece = [&](const PortraitPiece& pc, int sx, int sy) noexcept -> u8 {
        if (pc.code == 0u) return 15u;
        const int ex = sx - static_cast<int>(pc.dx);
        const int ey = sy - static_cast<int>(pc.dy);
        const int ew = static_cast<int>(pc.nx) * 16;
        const int eh = static_cast<int>(pc.ny) * 16;
        if (ex >= 0 && ex < ew && ey >= 0 && ey < eh) {
            const int tx = ex >> 4;
            const int ty = ey >> 4;
            const u32 tcode = (pc.code & ~0x0Fu) +
                              ((pc.code + static_cast<u32>(tx)) & 0x0Fu) +
                              static_cast<u32>(ty) * 0x10u;
            return sample_obj_px(gfx_4bpp, tcode, ex & 15, ey & 15);
        }
        return 15u;
    };

    auto sample_select_portrait = [&](const SelectPortraitSpec& sp, int sx, int sy) noexcept -> u8 {
        const int mw = static_cast<int>(sp.nx) * 16;
        const int mh = static_cast<int>(sp.ny) * 16;
        if (sx >= 0 && sx < mw && sy >= 0 && sy < mh) {
            const int tx = sx >> 4;
            const int ty = sy >> 4;
            const u32 tcode = (sp.main_code & ~0x0Fu) +
                              ((sp.main_code + static_cast<u32>(tx)) & 0x0Fu) +
                              static_cast<u32>(ty) * 0x10u;
            const u8 px = sample_obj_px(gfx_4bpp, tcode, sx & 15, sy & 15);
            if (px != 15u) return px;
        }
        const u8 p1 = sample_piece(sp.ex1, sx, sy);
        if (p1 != 15u) return p1;
        return sample_piece(sp.ex2, sx, sy);
    };

    // Helper: blit ONLY the bottom row (ty=1, 48x16) of official Capcom 1P/2P cursor sprites
    // (0x1BBAA..0x1BBAC / 0x1BBAD..0x1BBAF, pal 27) — excludes ty=0 cyan corner bracket!
    auto blit_official_badge = [&](u32 spr_code, int bx, int by, int ry0, int ry1, int c) noexcept {
        constexpr int ty = 1;
        for (int tx = 0; tx < 3; ++tx) {
            const u32 tcode = (spr_code & ~0x0Fu) +
                              ((spr_code + static_cast<u32>(tx)) & 0x0Fu) +
                              static_cast<u32>(ty) * 0x10u;
            for (int py = 0; py < 16; ++py) {
                const int dy = by + py;
                if (dy < ry0 + 2 || dy >= ry1 - 2 || dy < 0 || dy >= height) continue;
                const int lx = cell_edge_x(dy, c) + 2;
                const int rx = cell_edge_x(dy, c + 1) - 2;
                for (int px = 0; px < 16; ++px) {
                    const int dx = bx + tx * 16 + px;
                    if (dx < lx || dx >= rx || dx < 0 || dx >= width) continue;
                    const u8 cidx = sample_obj_px(gfx_4bpp, tcode, px, py);
                    if (cidx == 15u) continue;
                    fb[static_cast<std::size_t>(dy) * static_cast<std::size_t>(width) + static_cast<std::size_t>(dx)] =
                        static_cast<u16>((27u << 8u) | cidx);
                }
            }
        }
    };

    // 5. Draw all 20 cells (unified purple + auto-framed official Capcom select portraits + 3D borders)
    for (int r = 0; r < 4; ++r) {
        const int ry0 = kRowY[static_cast<std::size_t>(r)];
        const int ry1 = kRowY[static_cast<std::size_t>(r + 1)];
        const int cell_bot = (r == 3) ? (ry1 - 2) : ry1; // Rows 0..2 end right at next row's top border!
        const int inner_h  = std::max(1, cell_bot - (ry0 + 2));

        for (int c = 0; c < 5; ++c) {
            const auto& cell = kSelectGrid[static_cast<std::size_t>(r)][static_cast<std::size_t>(c)];
            const bool p1_here = p1_active && (state_.cursor_row[0] == static_cast<u8>(r)) && (state_.cursor_col[0] == static_cast<u8>(c));
            const bool p2_here = p2_active && (state_.cursor_row[1] == static_cast<u8>(r)) && (state_.cursor_col[1] == static_cast<u8>(c));

            u8 bg_idx = 0u;
            if (p1_here && p2_here)                   bg_idx = 4u;
            else if (p1_here)                         bg_idx = 2u;
            else if (p2_here)                         bg_idx = 3u;
            else if (cell.slot == SecretSlot::Shadow) bg_idx = 12u;

            // Compute exact non-transparent bounding box of the official Capcom select portrait
            // so every face fills the cell cleanly from top to bottom with zero clipping or gap!
            SelectPortraitSpec sp{};
            u8 port_pal = 0u;
            int bb_x0 = 0, bb_y0 = 0, bb_w = 1, bb_h = 1;
            bool has_portrait = false;
            if (cell.slot != SecretSlot::Random && cell.char_id <= 0x0024u) {
                sp = select_portrait_for(cell.char_id);
                if (sp.main_code != 0u) {
                    port_pal = (cell.slot == SecretSlot::Shadow)
                        ? kPalGridShadow
                        : ((cell.slot == SecretSlot::ZeroChunLi) ? kPalGridZeroChun : sp.pal);
                    int min_sx = 0, min_sy = 0;
                    int max_sx = static_cast<int>(sp.nx) * 16;
                    int max_sy = static_cast<int>(sp.ny) * 16;
                    auto expand_bounds = [&](const PortraitPiece& pc) noexcept {
                        if (pc.code == 0u) return;
                        min_sx = std::min(min_sx, static_cast<int>(pc.dx));
                        min_sy = std::min(min_sy, static_cast<int>(pc.dy));
                        max_sx = std::max(max_sx, static_cast<int>(pc.dx) + static_cast<int>(pc.nx) * 16);
                        max_sy = std::max(max_sy, static_cast<int>(pc.dy) + static_cast<int>(pc.ny) * 16);
                    };
                    expand_bounds(sp.ex1);
                    expand_bounds(sp.ex2);

                    int minx = max_sx, miny = max_sy, maxx = min_sx - 1, maxy = min_sy - 1;
                    for (int sy = min_sy; sy < max_sy; ++sy) {
                        for (int sx = min_sx; sx < max_sx; ++sx) {
                            if (sample_select_portrait(sp, sx, sy) != 15u) {
                                if (sx < minx) minx = sx;
                                if (sx > maxx) maxx = sx;
                                if (sy < miny) miny = sy;
                                if (sy > maxy) maxy = sy;
                            }
                        }
                    }
                    if (maxx >= minx && maxy >= miny) {
                        bb_x0 = minx;
                        bb_y0 = miny;
                        bb_w  = (maxx - minx) + 1;
                        bb_h  = (maxy - miny) + 1;
                        has_portrait = true;
                    }
                }
            }

            const int mid_y  = (ry0 + cell_bot) / 2;
            const int mid_x0 = cell_edge_x(mid_y, c);
            const int mid_x1 = cell_edge_x(mid_y, c + 1);
            const int mid_cx = (mid_x0 + mid_x1) / 2;
            // Fill 100% of the cell's exact interior height from cell_bot up to the top border
            // (zero purple gap at bottom or top in any of the 4 rows!), applying per-character
            // framing tweaks (Magneto/Bison/Charlie vertical nudge, Gambit collar shift, Akuma width).
            const int extra_h = (sp.nudge_y < 0) ? (-static_cast<int>(sp.nudge_y) + 1) : 0;
            const int dst_h = inner_h + extra_h;
            const int base_w = std::max(1, (bb_w * dst_h + bb_h / 2) / std::max(1, bb_h));
            const int dst_w = std::max(1, (base_w * static_cast<int>(sp.width_pct) + 50) / 100);
            const int dst_x0 = mid_cx - (dst_w / 2) + static_cast<int>(sp.nudge_x);
            const int dst_y0 = cell_bot - inner_h + static_cast<int>(sp.nudge_y);

            for (int y = ry0; y < ry1; ++y) {
                const int x0 = cell_edge_x(y, c);
                const int x1 = cell_edge_x(y, c + 1);
                const bool is_top_border = (y < ry0 + 2);
                const bool is_bot_border = (r == 3 && y >= ry1 - 2);
                const int gy_clamped = std::clamp(y - (ry0 + 2), 0, std::max(1, inner_h - 1));
                u8 grad_idx = static_cast<u8>((gy_clamped * 14) / std::max(1, inner_h - 1));
                if (cell.slot == SecretSlot::Shadow) {
                    grad_idx = std::min<u8>(14u, static_cast<u8>(grad_idx + 3u));
                }
                const u16 bg_px = (p1_here || p2_here)
                    ? static_cast<u16>((static_cast<u16>(kPalGridUi) << 8u) | bg_idx)
                    : static_cast<u16>((static_cast<u16>(kPalGridBg) << 8u) | grad_idx);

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
                    fb[static_cast<std::size_t>(y) * static_cast<std::size_t>(width) + static_cast<std::size_t>(x)] = bg_px;

                    if (has_portrait) {
                        const int rel_x = x - dst_x0;
                        const int rel_y = y - dst_y0;
                        if (rel_x >= 0 && rel_x < dst_w && rel_y >= 0 && rel_y < dst_h) {
                            const int sx = bb_x0 + (rel_x * bb_w) / dst_w;
                            const int sy = bb_y0 + (rel_y * bb_h) / dst_h;
                            const u8 px = sample_select_portrait(sp, sx, sy);
                            if (px != 15u) {
                                fb[static_cast<std::size_t>(y) * static_cast<std::size_t>(width) + static_cast<std::size_t>(x)] =
                                    static_cast<u16>((static_cast<u16>(port_pal) << 8u) | px);
                            }
                        }
                    }
                }
            }

            // Spec 022 XMVSF italic bold GoldFire '?' centered cleanly inside Random cell (Row 0 Col 2)
            if (cell.slot == SecretSlot::Random) {
                draw_fb_arcade_question(fb, width, height, mid_cx - 9, ry0 + 2 + (inner_h - 18) / 2, ry0, cell_bot, kPalGridUi);
            }

            // Official Capcom stylized 1P / 2P cursor sprites (pal 27, 48x16 bottom row only)
            // anchored cleanly at the bottom corners with zero overlap over character faces!
            if (p1_here) {
                const int bx = cell_edge_x(cell_bot, c) + 2;
                const int by = cell_bot - 15;
                blit_official_badge(kSprCursor1P, bx, by, ry0, cell_bot + 2, c);
            }
            if (p2_here) {
                const int bx = cell_edge_x(cell_bot, c + 1) - 48;
                const int by = cell_bot - 15;
                blit_official_badge(kSprCursor2P, bx, by, ry0, cell_bot + 2, c);
            }
        }
    }

    // 6. Re-composite foreground Character Select OBJ sprites (animated fighter previews like
    //    Juggernaut's fist, Sabretooth's legs, Ryu/Ken's feet, and orange character nameplates)
    //    ON TOP of the 4x5 trapezoid grid in exact CPS-2 painter's order (0 -> last_entry - 1),
    //    excluding Capcom's original 4x4 grid portraits/cursors (code 0x1B900..0x1BBFF, pal 27).
    const auto obj = bus.active_obj_ram();
    const auto& ppu = bus.ppu();
    const int origin_x = 256 - (width / 2);
    constexpr int origin_y = 16;
    const int obj_xoffs_reg = static_cast<int>(ppu.obj_x_offset() & 0x3FFu);
    const int obj_yoffs_reg = static_cast<int>(ppu.obj_y_offset() & 0x3FFu);
    const int xoffs = 64 - obj_xoffs_reg;
    const int yoffs = 16 - obj_yoffs_reg;
    // Exact CPS-2 Scroll 2 (portrait grid) priority: only OBJs with spr_prio > sc2_prio
    // belong in front of the grid (excludes low-prio giant gray portrait backdrops behind Row 0!).
    const u8 sc2_prio = static_cast<u8>((ppu.obj_priority_ctrl() >> 8u) & 7u);

    const std::size_t max_entries = obj.size() / 8u;
    for (std::size_t idx = 0u; idx < max_entries; ++idx) {
        const std::size_t off = idx * 8u;
        const u16 xw = read_be16(obj.data() + off + 0u);
        const u16 yw = read_be16(obj.data() + off + 2u);
        const u16 cw = read_be16(obj.data() + off + 4u);
        const u16 aw = read_be16(obj.data() + off + 6u);
        if (yw >= 0x8000u || aw >= 0xFF00u) break;
        if (xw == 0u && yw == 0u && cw == 0u && aw == 0u) continue;

        const u8  spr_prio = static_cast<u8>((xw >> 13u) & 7u);
        if (spr_prio <= sc2_prio) continue;

        const u32 code = static_cast<u32>(cw) | ((static_cast<u32>(yw) & 0x6000u) << 3u);
        const u8  pal  = static_cast<u8>(aw & 0x001Fu);
        // Skip original 4x4 grid portraits, Akuma floating frame/portrait, and 1P/2P cursors
        if ((code >= 0x1B900u && code <= 0x1BBFFu) || pal == 27u) continue;

        const bool flip_x    = (aw & 0x0020u) != 0u;
        const bool flip_y    = (aw & 0x0040u) != 0u;
        const bool fixed_pos = (aw & 0x0080u) != 0u;
        const int nx = static_cast<int>((aw >> 8u) & 0x0Fu) + 1;
        const int ny = static_cast<int>((aw >> 12u) & 0x0Fu) + 1;

        int base_x = static_cast<int>(xw & 0x3FFu);
        int base_y = static_cast<int>(yw & 0x3FFu);
        if (fixed_pos) {
            base_x += obj_xoffs_reg;
            base_y += obj_yoffs_reg;
        }
        base_x = (base_x + xoffs) & 0x3FF;
        base_y = (base_y + yoffs) & 0x3FF;
        if (base_x >= 0x300) base_x -= 0x400;
        if (base_y >= 0x300) base_y -= 0x400;

        const int scr_x0 = base_x - origin_x;
        const int scr_y0 = base_y - origin_y;
        const int scr_x1 = scr_x0 + nx * 16;
        const int scr_y1 = scr_y0 + ny * 16;
        // Fast reject sprites that don't intersect the 4x5 trapezoid bounding box
        if (scr_y1 <= kTopY || scr_y0 >= kBotY || scr_x1 <= kBotLeft || scr_x0 >= kBotRight) continue;

        for (int ty = 0; ty < ny; ++ty) {
            const int sy = scr_y0 + ty * 16;
            if (sy >= kBotY || sy + 16 <= kTopY) continue;
            const int tile_row = flip_y ? (ny - 1 - ty) : ty;

            for (int tx = 0; tx < nx; ++tx) {
                const int sx = scr_x0 + tx * 16;
                if (sx >= kBotRight || sx + 16 <= kBotLeft) continue;
                const int tile_col = flip_x ? (nx - 1 - tx) : tx;
                const u32 tcode = (code & ~0x0Fu) +
                                  ((code + static_cast<u32>(tile_col)) & 0x0Fu) +
                                  static_cast<u32>(tile_row) * 0x10u;

                for (int py = 0; py < 16; ++py) {
                    const int dy = sy + py;
                    if (dy < kTopY || dy >= kBotY || dy < 0 || dy >= height) continue;
                    const int trap_lx = row_left_x(dy);
                    const int trap_rx = row_right_x(dy);
                    const int src_y = flip_y ? (15 - py) : py;
                    const std::size_t row_off = static_cast<std::size_t>(dy) * static_cast<std::size_t>(width);

                    for (int px = 0; px < 16; ++px) {
                        const int dx = sx + px;
                        if (dx < trap_lx || dx >= trap_rx || dx < 0 || dx >= width) continue;
                        const int src_x = flip_x ? (15 - px) : px;
                        const u8 cidx = sample_obj_px(gfx_4bpp, tcode, src_x, src_y);
                        if (cidx == 15u) continue;
                        fb[row_off + static_cast<std::size_t>(dx)] =
                            static_cast<u16>((static_cast<u16>(pal) << 8u) | cidx);
                    }
                }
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
