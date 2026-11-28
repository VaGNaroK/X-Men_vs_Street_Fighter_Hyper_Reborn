#include "xmvsf/hal/secret_roster.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <string>

namespace xmvsf::hal {

namespace {

// ============================================================================
// Verified XMVSF (Euro 961023) CPS-2 Work RAM Addresses (A5 = 0xFF8000)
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
constexpr u32 kOffHitstop    = 0x004Eu; // word: hitstop / freeze timer (0 = not frozen)
constexpr u32 kOffCharId2    = 0x0052u; // word: doubled char ID (0x00..0x24)
constexpr u32 kOffHitState   = 0x00D5u; // byte: 0 = normal/moving/attacking, !=0 = hitstun/thrown/knocked down
constexpr u32 kOffFighterHp    = 0x0210u; // word: REAL current green HP (0..144)
constexpr u32 kOffSuperGauge   = 0x0212u; // word: 0x00..0x8F per level (0x90 = level up)
constexpr u32 kOffSuperLevel   = 0x0214u; // byte: 0..3
constexpr u32 kOffFighterRedHp = 0x021Au; // word: red recoverable health cap (0..144, >= $210)
constexpr u32 kOffTaggedOut    = 0x0220u; // byte: 0=on-screen active, !=0=tagged out/off-screen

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
// Native CPS-2 OBJ Sprite Blitter for Official Capcom Select Screen Windows
// ============================================================================
// Exact verified XMVSF Capcom select screen sprite codes from OBJ RAM:
constexpr u32 kSprFrameCorner = 0x1B9AFu; // 1x1 chamfered border + backdrop corner (pal 3)
constexpr u32 kSprFrameMid    = 0x1B9BFu; // 1x1 top/bottom border + backdrop center (pal 3)
constexpr u32 kSprAkumaPort   = 0x1BA7Du; // 3x2 Akuma portrait (pal 26)
constexpr u32 kSprChunPort    = 0x1BA5Cu; // 3x2 Chun-Li portrait (pal 20)
constexpr u32 kSprCharliePort = 0x1BA50u; // 4x2 Charlie portrait (pal 11)
constexpr u32 kSprCursor1P    = 0x1BB9Au; // 3x2 official Capcom 1P cursor frame (pal 27)
constexpr u32 kSprCursor2P    = 0x1BB9Du; // 3x2 official Capcom 2P cursor frame (pal 27)

// High unused palette slots in live_pal[0..255] (CPS-2 hardware uses 0..191)
constexpr u8 kPalZeroChunPort  = 248u;
constexpr u8 kPalShadowPort    = 249u;
constexpr u8 kPalZeroChunFrame = 250u;
constexpr u8 kPalShadowFrame   = 251u;

[[nodiscard]] inline u8 sample_obj_px(std::span<const u8> gfx, u32 tile_code, int px, int py) noexcept {
    const std::size_t off = static_cast<std::size_t>(tile_code) * 128u +
                            static_cast<std::size_t>(py) * 8u +
                            static_cast<std::size_t>(px >> 1);
    if (off >= gfx.size()) return 15u;
    const u8 packed = gfx[off];
    return (px & 1) ? static_cast<u8>((packed >> 4) & 0x0Fu) : static_cast<u8>(packed & 0x0Fu);
}

void blit_cps2_sprite_clipped(
    std::span<const u8> gfx,
    std::vector<u16>& fb,
    int fb_w,
    int fb_h,
    int dst_x,
    int dst_y,
    u32 base_code,
    int nx,
    int ny,
    bool flip_x,
    bool flip_y,
    u8 pal,
    int clip_x0,
    int clip_y0,
    int clip_x1,
    int clip_y1) noexcept {
    const int cx0 = std::max(0, clip_x0);
    const int cy0 = std::max(0, clip_y0);
    const int cx1 = std::min(fb_w, clip_x1);
    const int cy1 = std::min(fb_h, clip_y1);
    if (cx0 >= cx1 || cy0 >= cy1) return;

    const u16 pal_hi = static_cast<u16>(static_cast<u16>(pal) << 8);
    for (int ty = 0; ty < ny; ++ty) {
        const int sy = dst_y + ty * 16;
        if (sy >= cy1 || sy + 16 <= cy0) continue;
        const int tile_row = flip_y ? (ny - 1 - ty) : ty;
        for (int tx = 0; tx < nx; ++tx) {
            const int sx = dst_x + tx * 16;
            if (sx >= cx1 || sx + 16 <= cx0) continue;
            const int tile_col = flip_x ? (nx - 1 - tx) : tx;
            const u32 tile_code = (base_code & ~0x0Fu) +
                                  ((base_code + static_cast<u32>(tile_col)) & 0x0Fu) +
                                  static_cast<u32>(tile_row) * 0x10u;

            for (int py = 0; py < 16; ++py) {
                const int dy = sy + py;
                if (dy < cy0 || dy >= cy1) continue;
                const int src_y = flip_y ? (15 - py) : py;
                const std::size_t row_off = static_cast<std::size_t>(dy) * static_cast<std::size_t>(fb_w);
                for (int px = 0; px < 16; ++px) {
                    const int dx = sx + px;
                    if (dx < cx0 || dx >= cx1) continue;
                    const int src_x = flip_x ? (15 - px) : px;
                    const u8 cidx = sample_obj_px(gfx, tile_code, src_x, src_y);
                    if (cidx == 15u) continue;
                    fb[row_off + static_cast<std::size_t>(dx)] = static_cast<u16>(pal_hi | cidx);
                }
            }
        }
    }
}

/// Draws Capcom's exact 48x32 chamfered portrait window (6x 16x16 tiles matching obj[196..201]).
void blit_capcom_secret_frame(
    std::span<const u8> gfx,
    std::vector<u16>& fb,
    int fb_w,
    int fb_h,
    int bx,
    int by,
    u8 frame_pal) noexcept {
    // Top row: TL corner (flip H+V), top mid (flip H+V), TR corner (flip V)
    blit_cps2_sprite_clipped(gfx, fb, fb_w, fb_h, bx + 0,  by + 0,  kSprFrameCorner, 1, 1, true,  true,  frame_pal, bx, by, bx + 48, by + 32);
    blit_cps2_sprite_clipped(gfx, fb, fb_w, fb_h, bx + 16, by + 0,  kSprFrameMid,    1, 1, true,  true,  frame_pal, bx, by, bx + 48, by + 32);
    blit_cps2_sprite_clipped(gfx, fb, fb_w, fb_h, bx + 32, by + 0,  kSprFrameCorner, 1, 1, false, true,  frame_pal, bx, by, bx + 48, by + 32);
    // Bottom row: BL corner (flip H), bottom mid (no flip), BR corner (no flip)
    blit_cps2_sprite_clipped(gfx, fb, fb_w, fb_h, bx + 0,  by + 16, kSprFrameCorner, 1, 1, true,  false, frame_pal, bx, by, bx + 48, by + 32);
    blit_cps2_sprite_clipped(gfx, fb, fb_w, fb_h, bx + 16, by + 16, kSprFrameMid,    1, 1, false, false, frame_pal, bx, by, bx + 48, by + 32);
    blit_cps2_sprite_clipped(gfx, fb, fb_w, fb_h, bx + 32, by + 16, kSprFrameCorner, 1, 1, false, false, frame_pal, bx, by, bx + 48, by + 32);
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
        state_.prev_left = {};
        state_.prev_right = {};
        state_.prev_down = {};
        state_.prev_picking_first = {};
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
            state_.prev_picking_first[pi] = 0u;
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
        }
        state_.prev_picking_first[pi] = picking_first ? 1u : 0u;

        // Only intercept while actively moving the cursor (state_word 0 = Char 1, 4 = Char 2)
        const bool actively_picking = (state_word == 0u || state_word == 4u);
        PlayerInput& pinp = (p == 0) ? bus.input().p1 : bus.input().p2;
        const bool cur_left  = pinp.left;
        const bool cur_right = pinp.right;
        const bool cur_down  = pinp.down;
        const bool edge_left  = cur_left && (state_.prev_left[pi] == 0u);
        const bool edge_right = cur_right && (state_.prev_right[pi] == 0u);
        const bool edge_down  = cur_down && (state_.prev_down[pi] == 0u);
        state_.prev_left[pi]  = cur_left ? 1u : 0u;
        state_.prev_right[pi] = cur_right ? 1u : 0u;
        state_.prev_down[pi]  = cur_down ? 1u : 0u;

        if (!actively_picking) {
            // Player is in confirm flash (state_word 2 or 6) or speed select (8)
            continue;
        }

        // Clear lock flash once cursor is moving again
        state_.lock_flash_slot[pi] = 0u;

        const int pick_idx = (locked_count == 0u) ? 0 : 1;
        const u16 cur_char = get_player_select_char(bus, p, pick_idx);
        const u16 first_char = (pick_idx == 1) ? get_player_select_char(bus, p, 0) : 0xFFFFu;

        const auto slot = static_cast<SecretSlot>(state_.hover_slot[pi]);
        if (slot == SecretSlot::None) {
            if (cur_char == kCharAkuma) {
                state_.on_akuma_mask |= pbit;
                if (edge_left) {
                    // LEFT from Akuma -> ZERO CHUN-LI (0x24)
                    if (pick_idx == 1 && (first_char == kCharChunLi || first_char == kCharZeroChunLi)) {
                        state_.dup_warn_timer[pi] = 24u;
                    } else {
                        state_.hover_slot[pi] = static_cast<u8>(SecretSlot::ZeroChunLi);
                        set_player_select_char(bus, p, pick_idx, kCharZeroChunLi);
                        pinp.left = pinp.right = pinp.up = pinp.down = false;
                    }
                } else if (edge_right) {
                    // RIGHT from Akuma -> SHADOW (Charlie 0x20 + Shadow mode)
                    if (pick_idx == 1 && first_char == kCharCharlie) {
                        state_.dup_warn_timer[pi] = 24u;
                    } else {
                        state_.hover_slot[pi] = static_cast<u8>(SecretSlot::Shadow);
                        set_player_select_char(bus, p, pick_idx, kCharCharlie);
                        pinp.left = pinp.right = pinp.up = pinp.down = false;
                    }
                }
            }
        } else if (slot == SecretSlot::ZeroChunLi) {
            // Keep M68k grid table from jumping away while hovering in secret slot
            pinp.left = pinp.right = pinp.up = pinp.down = false;
            if (edge_right) {
                // Return to Akuma
                state_.hover_slot[pi] = static_cast<u8>(SecretSlot::None);
                set_player_select_char(bus, p, pick_idx, kCharAkuma);
            } else if (edge_down) {
                // Drop to Magneto (or Juggernaut if Magneto already picked as Char 1)
                state_.hover_slot[pi] = static_cast<u8>(SecretSlot::None);
                const u16 dest = (pick_idx == 1 && first_char == kCharMagneto) ? kCharJuggernaut : kCharMagneto;
                set_player_select_char(bus, p, pick_idx, dest);
            } else {
                // Ensure char ID stays locked at 0x24 (Zero Chun-Li) until confirmed
                set_player_select_char(bus, p, pick_idx, kCharZeroChunLi);
            }
        } else if (slot == SecretSlot::Shadow) {
            pinp.left = pinp.right = pinp.up = pinp.down = false;
            if (edge_left) {
                // Return to Akuma
                state_.hover_slot[pi] = static_cast<u8>(SecretSlot::None);
                set_player_select_char(bus, p, pick_idx, kCharAkuma);
            } else if (edge_down) {
                // Drop to Dhalsim (or M. Bison if Dhalsim already picked as Char 1)
                state_.hover_slot[pi] = static_cast<u8>(SecretSlot::None);
                const u16 dest = (pick_idx == 1 && first_char == kCharDhalsim) ? kCharBison : kCharDhalsim;
                set_player_select_char(bus, p, pick_idx, dest);
            } else {
                // Ensure char ID stays locked at 0x20 (Charlie -> Shadow) until confirmed
                set_player_select_char(bus, p, pick_idx, kCharCharlie);
            }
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

    // Identify currently on-screen fighter per team (tagged_out == 0)
    auto find_active_slot = [&](int team) noexcept -> int {
        const int s0 = team & 1;       // Point (0 or 1)
        const int s1 = 2 + (team & 1); // Partner (2 or 3)
        if (bus.read8(kAddrFighterBase[static_cast<std::size_t>(s0)] + kOffTaggedOut) == 0u) return s0;
        if (bus.read8(kAddrFighterBase[static_cast<std::size_t>(s1)] + kOffTaggedOut) == 0u) return s1;
        return s0;
    };

    const std::array<int, 2> active_slot = {find_active_slot(0), find_active_slot(1)};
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
            const u16 hitstop   = bus.read16(fbase + kOffHitstop);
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
            const int partner_slot = (active_slot[static_cast<std::size_t>(team)] < 2)
                ? (2 + team) : team;
            const u32 pbase = kAddrFighterBase[static_cast<std::size_t>(partner_slot)];
            if (bus.read16(pbase + kOffCharId2) == kCharZeroChunLi &&
                bus.read8(pbase + kOffTaggedOut) != 0u) {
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
    std::size_t count = 0u;
    for (int p = 0; p < 2; ++p) {
        const auto slot = static_cast<SecretSlot>(state_.hover_slot[static_cast<std::size_t>(p)]);
        if (slot == SecretSlot::ZeroChunLi) {
            // Suppress duplicate lower-grid 1P/2P cursor over Chun-Li (Row 2 Col 3)
            out[count++] = ObjSuppressRegion{ox + 180, 114, ox + 260, 158, 27u};
        } else if (slot == SecretSlot::Shadow) {
            // Suppress duplicate lower-grid 1P/2P cursor over Charlie (Row 3 Col 4)
            out[count++] = ObjSuppressRegion{ox + 240, 138, ox + 336, 182, 27u};
        }
    }
    return count;
}

void SecretRoster::render_native_select_slots(
    const MemoryBus& /*bus*/,
    std::span<const u8> gfx_4bpp,
    int width,
    int height,
    std::vector<u16>& fb,
    std::span<Rgba8, kCps2PaletteColors> live_pal) const noexcept {
    if (!is_secret_row_visible() || gfx_4bpp.empty()) return;
    if (fb.size() < static_cast<std::size_t>(width) * static_cast<std::size_t>(height)) return;

    const int ox = (width - kCps2NativeWidth) / 2;
    const int zero_x   = ox + 116; // 4px gap left of Akuma (matching grid spacing)
    const int akuma_x  = ox + 168; // Exact Akuma native X
    const int shadow_x = ox + 220; // 4px gap right of Akuma
    const int row_y    = 71;       // Exact Akuma native Y

    const bool p1_zero   = (static_cast<SecretSlot>(state_.hover_slot[0]) == SecretSlot::ZeroChunLi);
    const bool p2_zero   = (static_cast<SecretSlot>(state_.hover_slot[1]) == SecretSlot::ZeroChunLi);
    const bool p1_shadow = (static_cast<SecretSlot>(state_.hover_slot[0]) == SecretSlot::Shadow);
    const bool p2_shadow = (static_cast<SecretSlot>(state_.hover_slot[1]) == SecretSlot::Shadow);
    const bool zero_sel   = p1_zero || p2_zero;
    const bool shadow_sel = p1_shadow || p2_shadow;

    // 1. Build native high-slot palettes in live_pal (cloned from Capcom's live select screen palettes!)
    // Zero Chun-Li portrait palette (248): cloned from live Chun-Li (pal 20) with rich SFA royal-blue/gold pop
    for (u32 c = 0u; c < 16u; ++c) {
        Rgba8 col = live_pal[20u * 16u + c];
        if (c < 15u && col.b > col.r + 24 && col.b > col.g) {
            // Enhance SFA royal-blue tones slightly so Zero Chun-Li reads distinct at a glance
            col.b = static_cast<u8>(std::min(255, static_cast<int>(col.b) + 32));
            col.g = static_cast<u8>(std::min(255, static_cast<int>(col.g) + 18));
        }
        live_pal[static_cast<std::size_t>(kPalZeroChunPort) * 16u + c] = col;
    }

    // Shadow portrait palette (249): cloned from live Charlie (pal 11) -> MSHVSF obsidian + glowing visor eyes!
    const bool eye_pulse = ((state_.anim_frame / 8u) & 1u) != 0u;
    for (u32 c = 0u; c < 16u; ++c) {
        if (c == 15u) {
            live_pal[static_cast<std::size_t>(kPalShadowPort) * 16u + c] = Rgba8{0, 0, 0, 0};
            continue;
        }
        const Rgba8 src = live_pal[11u * 16u + c];
        const int lum = (static_cast<int>(src.r) * 77 + static_cast<int>(src.g) * 150 + static_cast<int>(src.b) * 29) >> 8;
        const bool is_white_glint = (src.r >= 210u && src.g >= 210u && src.b >= 190u);
        Rgba8 dst{};
        if (is_white_glint) {
            // Pure white highlight (eye / visor glint) -> piercing golden-yellow / red flash!
            dst = eye_pulse ? Rgba8{255, 240, 72, 255} : Rgba8{255, 96, 48, 255};
        } else if (lum >= 150) {
            // Spiky hair & bright jacket highlight -> sleek midnight-cobalt silhouette rim
            dst = Rgba8{
                static_cast<u8>(lum / 5),
                static_cast<u8>(lum / 4),
                static_cast<u8>(std::min(255, (lum * 3) / 5 + 16)),
                255
            };
        } else {
            // Skin & deep jacket tones -> dark obsidian-indigo shadow
            dst = Rgba8{
                static_cast<u8>(lum / 6),
                static_cast<u8>(lum / 6),
                static_cast<u8>(std::min(255, (lum / 3) + 18)),
                255
            };
        }
        live_pal[static_cast<std::size_t>(kPalShadowPort) * 16u + c] = dst;
    }

    // Frame palettes (250 = Zero Chun-Li, 251 = Shadow): cloned from Capcom's exact Akuma frame (pal 3)
    for (u32 c = 0u; c < 16u; ++c) {
        live_pal[static_cast<std::size_t>(kPalZeroChunFrame) * 16u + c] = live_pal[3u * 16u + c];
        live_pal[static_cast<std::size_t>(kPalShadowFrame) * 16u + c]   = live_pal[3u * 16u + c];
    }
    // Index 0 = inner window backdrop (Capcom arcade yellow when selected, deep SFA sapphire / Shadow violet otherwise)
    live_pal[static_cast<std::size_t>(kPalZeroChunFrame) * 16u + 0u] =
        zero_sel ? Rgba8{255, 232, 32, 255} : Rgba8{32, 48, 168, 255};
    live_pal[static_cast<std::size_t>(kPalShadowFrame) * 16u + 0u] =
        shadow_sel ? Rgba8{96, 48, 224, 255} : Rgba8{24, 12, 68, 255};

    // 2. Render LEFT secret window: ZERO CHUN-LI (official Capcom frame + official Chun-Li 0x1BA5C sprite)
    blit_capcom_secret_frame(gfx_4bpp, fb, width, height, zero_x, row_y, kPalZeroChunFrame);
    blit_cps2_sprite_clipped(
        gfx_4bpp, fb, width, height,
        zero_x, row_y + 7, kSprChunPort, 3, 2, false, false, kPalZeroChunPort,
        zero_x + 1, row_y + 1, zero_x + 47, row_y + 31);
    if (p1_zero) {
        blit_cps2_sprite_clipped(
            gfx_4bpp, fb, width, height,
            zero_x, row_y, kSprCursor1P, 3, 2, false, false, 27u,
            zero_x, row_y, zero_x + 48, row_y + 32);
    }
    if (p2_zero) {
        blit_cps2_sprite_clipped(
            gfx_4bpp, fb, width, height,
            zero_x, row_y, kSprCursor2P, 3, 2, false, false, 27u,
            zero_x, row_y, zero_x + 48, row_y + 32);
    }

    // 3. Keep CENTER Akuma native portrait visible when players slide Left/Right onto Zero Chun-Li or Shadow
    if (state_.on_akuma_mask == 0u) {
        blit_capcom_secret_frame(gfx_4bpp, fb, width, height, akuma_x, row_y, 3u);
        blit_cps2_sprite_clipped(
            gfx_4bpp, fb, width, height,
            akuma_x, row_y, kSprAkumaPort, 3, 2, false, false, 26u,
            akuma_x + 1, row_y + 1, akuma_x + 47, row_y + 31);
    }

    // 4. Render RIGHT secret window: SHADOW (official Capcom frame + official Charlie 0x1BA50 sprite in Shadow palette)
    blit_capcom_secret_frame(gfx_4bpp, fb, width, height, shadow_x, row_y, kPalShadowFrame);
    blit_cps2_sprite_clipped(
        gfx_4bpp, fb, width, height,
        shadow_x - 6, row_y + 3, kSprCharliePort, 4, 2, false, false, kPalShadowPort,
        shadow_x + 1, row_y + 1, shadow_x + 47, row_y + 31);
    if (p1_shadow) {
        blit_cps2_sprite_clipped(
            gfx_4bpp, fb, width, height,
            shadow_x, row_y, kSprCursor1P, 3, 2, false, false, 27u,
            shadow_x, row_y, shadow_x + 48, row_y + 32);
    }
    if (p2_shadow) {
        blit_cps2_sprite_clipped(
            gfx_4bpp, fb, width, height,
            shadow_x, row_y, kSprCursor2P, 3, 2, false, false, 27u,
            shadow_x, row_y, shadow_x + 48, row_y + 32);
    }
}

bool SecretRoster::needs_overlay() const noexcept {
    if (!enabled_ || state_.in_char_select == 0u) return false;
    return state_.hover_slot[0] != 0u || state_.hover_slot[1] != 0u ||
           state_.lock_flash_slot[0] != 0u || state_.lock_flash_slot[1] != 0u;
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
    const bool p1_zero   = (static_cast<SecretSlot>(state_.hover_slot[0]) == SecretSlot::ZeroChunLi);
    const bool p2_zero   = (static_cast<SecretSlot>(state_.hover_slot[1]) == SecretSlot::ZeroChunLi);
    const bool p1_shadow = (static_cast<SecretSlot>(state_.hover_slot[0]) == SecretSlot::Shadow);
    const bool p2_shadow = (static_cast<SecretSlot>(state_.hover_slot[1]) == SecretSlot::Shadow);

    // Sleek "SHADOW" / "ZERO CHUN" nameplate directly over the preview character name under their feet
    const u8 active_players = bus.read8(kAddrActivePlayers);
    if ((active_players & 1u) != 0u &&
        (p1_shadow || static_cast<SecretSlot>(state_.lock_flash_slot[0]) == SecretSlot::Shadow)) {
        fill_box(out_rgba, canvas_w, canvas_h, ox + 16, 144, 68, 12, Color{10, 8, 28, 240});
        stroke_box(out_rgba, canvas_w, canvas_h, ox + 16, 144, 68, 12, Color{108, 212, 255, 255});
        draw_text5(out_rgba, canvas_w, canvas_h, ox + 32, 147, "SHADOW", Color{176, 196, 255, 255});
    }
    if ((active_players & 2u) != 0u &&
        (p2_shadow || static_cast<SecretSlot>(state_.lock_flash_slot[1]) == SecretSlot::Shadow)) {
        fill_box(out_rgba, canvas_w, canvas_h, ox + 300, 144, 68, 12, Color{10, 8, 28, 240});
        stroke_box(out_rgba, canvas_w, canvas_h, ox + 300, 144, 68, 12, Color{108, 212, 255, 255});
        draw_text5(out_rgba, canvas_w, canvas_h, ox + 316, 147, "SHADOW", Color{176, 196, 255, 255});
    }
    if ((active_players & 1u) != 0u &&
        (p1_zero || static_cast<SecretSlot>(state_.lock_flash_slot[0]) == SecretSlot::ZeroChunLi)) {
        fill_box(out_rgba, canvas_w, canvas_h, ox + 14, 144, 72, 12, Color{10, 22, 54, 240});
        stroke_box(out_rgba, canvas_w, canvas_h, ox + 14, 144, 72, 12, Color{120, 236, 255, 255});
        draw_text5(out_rgba, canvas_w, canvas_h, ox + 20, 147, "ZERO CHUN", Color{140, 244, 255, 255});
    }
    if ((active_players & 2u) != 0u &&
        (p2_zero || static_cast<SecretSlot>(state_.lock_flash_slot[1]) == SecretSlot::ZeroChunLi)) {
        fill_box(out_rgba, canvas_w, canvas_h, ox + 298, 144, 72, 12, Color{10, 22, 54, 240});
        stroke_box(out_rgba, canvas_w, canvas_h, ox + 298, 144, 72, 12, Color{120, 236, 255, 255});
        draw_text5(out_rgba, canvas_w, canvas_h, ox + 304, 147, "ZERO CHUN", Color{140, 244, 255, 255});
    }
}

} // namespace xmvsf::hal
