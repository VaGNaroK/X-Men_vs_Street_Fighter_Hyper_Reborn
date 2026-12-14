#include "xmvsf/hal/parry_system.hpp"
#include "xmvsf/hal/xmvsf_ram_map.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdio>
#include <string>

namespace xmvsf::hal {

namespace {

// ============================================================================
// Verified XMVSF (Euro 961004) CPS-2 Work RAM Addresses (A5 = 0xFF8000)
// ============================================================================
constexpr u32 kAddrRoundState = 0xFF5000u; // -$3000(A5): 0x08 = active fighting round
constexpr u32 kAddrGameMode   = 0xFF5104u; // -$2EFC(A5): 0x08 = Battle
constexpr std::array<u32, 4> kAddrFighterBase = {0xFF4000u, 0xFF4400u, 0xFF4800u, 0xFF4C00u};
constexpr std::array<u32, 2> kAddrTeamActiveHp = {0xFF5040u, 0xFF5044u};
constexpr std::array<u32, 4> kFighterObjPalStart = {12u, 15u, 18u, 21u};

// Fighter struct offsets verified from recomp_out/
constexpr u32 kOffPosX         = 0x000Cu; // long: 16.16 X position
constexpr u32 kOffPosY         = 0x0010u; // long: 16.16 Y position
constexpr u32 kOffVelX         = 0x0014u; // long: 16.16 X velocity
constexpr u32 kOffAccX         = 0x0018u; // long: 16.16 X accel
constexpr u32 kOffCamLayer     = 0x0030u; // byte: camera layer index into 0x01E7EC
constexpr u32 kOffAnimTimer    = 0x003Eu; // word: animation frame countdown (sub_001AC2)
constexpr u32 kOffSpritePtr    = 0x0040u; // long: active ROM sprite pointer
constexpr u32 kOffCharId2      = 0x0052u; // word: character ID * 2 (0x00..0x24 even)
constexpr u32 kOffAnimMeta1    = 0x0066u; // word: cape/attachment meta1 (0 hides detached standing cape)
constexpr u32 kOffHitstop      = 0x0085u; // byte: hitstop freeze timer (sub_014BA4)
constexpr u32 kOffStateAction  = 0x00A0u; // byte: 0x24 = Ground Guard, 0x26 = Air Guard
constexpr u32 kOffOppPtr       = 0x00B0u; // long: attacker's registered target pointer ($B0)
constexpr u32 kOffFacing       = 0x00A3u; // byte: 1 = facing right (opp_x >= my_x), 0 = facing left (sub_012604)
constexpr u32 kOffPosture      = 0x00A4u; // byte: 0 = stand, 2 = crouch, 4 = airborne, 6 = downed
constexpr u32 kOffGuardCnt     = 0x011Cu; // byte: incremented by sub_01576C on every guard contact!
constexpr u32 kOffGuardTimer   = 0x013Au; // byte: guard/pushblock timer (set 0x14 by sub_015916)
constexpr u32 kOffAutoGuard    = 0x0147u; // byte: Capcom native guard eligibility hook (sub_01585A)
constexpr u32 kOffHitHeight    = 0x00E2u; // byte: low nibble 0x02=High/Overhead, 0x04=Low, 0x00=Mid
constexpr u32 kOffGuardStun    = 0x00E4u; // byte: guard stun level
constexpr u32 kOffGuardFlag    = 0x00F1u; // byte: guard stun flag (set 0x0C by sub_015916)
constexpr u32 kOffFighterHp    = 0x0210u; // word: real green HP (0..144)
constexpr u32 kOffSuperGauge   = 0x0212u; // word: 0..143 per Super stock
constexpr u32 kOffSuperLevel   = 0x0214u; // byte: 0..3
constexpr u32 kOffFighterRedHp = 0x021Au; // word: red recoverable health cap (0..144)

constexpr u16 kMaxHp           = 0x0090u; // 144
constexpr u16 kSuperLevelCap   = 0x0090u; // 144
constexpr u8  kMaxSuperStock   = 3u;
constexpr u16 kParryMeterBonus = 14u;     // +14 Super meter per Parry (~10% of a stock)

// Universal CPS-2 animation table (Euro 961004) for Light Punch (LP) arm-deflect pose
constexpr u32 kRomAnimTable    = 0x0008A918u;
constexpr u32 kRomLimit        = 0x00380000u;
constexpr u32 kBankStandLP     = 0x0010u; // Standing LP (D1=0x00) -> High/Mid Parry pose
constexpr u32 kBankCrouchLP    = 0x0014u; // Crouching LP (D1=0x00) -> Low Parry pose
constexpr u32 kBankJumpLP      = 0x0018u; // Jumping LP (D1=0x00) -> Air Parry pose

/// Resolve the active extended-arm Light Punch sprite pointer from Capcom's universal table.
[[nodiscard]] u32 resolve_lp_parry_sprite(const MemoryBus& bus, u16 char_id2, u8 parry_kind) noexcept {
    if (char_id2 > 0x0024u || (char_id2 & 1u) != 0u || char_id2 == 0x0010u) return 0u;
    const u32 root = bus.read32(kRomAnimTable + static_cast<u32>(char_id2) * 2u);
    if (root < 0x00010000u || root >= kRomLimit) return 0u;

    const u32 bank_d0 = (parry_kind == 1u) ? kBankJumpLP
                      : (parry_kind == 2u) ? kBankCrouchLP : kBankStandLP;
    const i16 bank_off = static_cast<i16>(bus.read16(root + bank_d0));
    const i32 bank_signed = static_cast<i32>(root) + static_cast<i32>(bank_off);
    if (bank_signed < 0x00010000 || bank_signed >= static_cast<i32>(kRomLimit)) return 0u;
    const u32 bank = static_cast<u32>(bank_signed);

    const u16 seq_off = bus.read16(bank); // D1 = 0x00 -> LP
    const u32 seq = bank + static_cast<u32>(seq_off);
    if (seq < 0x00010000u || seq + 16u >= kRomLimit) return 0u;

    u16 count = 0u;
    u32 p = seq;
    while (count < 16u && p + 16u < kRomLimit) {
        const u16 dur = bus.read16(p + 2u);
        ++count;
        p += 16u;
        if ((dur & 0x8000u) != 0u || (dur & 0x7FFFu) == 0u) break;
    }
    if (count == 0u) return 0u;

    // Middle keyframe (count / 2) is the crisp extended-arm active LP pose (SF3 Parry deflect look!)
    const u16 active_kf = static_cast<u16>(count / 2u);
    const u32 spr_ptr = bus.read32(seq + static_cast<u32>(active_kf) * 16u + 4u);
    return (spr_ptr >= 0x00010000u && spr_ptr < kRomLimit) ? spr_ptr : 0u;
}

/// Finds the hardware slot that actually produced the hit on `defender_slot`.
/// Capcom's character routines register every attack against `$B0(A6)` (their target pointer,
/// verified in `recomp_out` sub_015482 / 07CB54 families), so the attacking slot — Point or
/// MvC2 Assist — is the active fighter whose `$B0` points at the defender while executing a
/// special/attack (`$A0 == 0x2A`). Returns -1 when no fighter owns the contact (projectile).
[[nodiscard]] int find_attacking_slot(const MemoryBus& bus, int defender_slot) noexcept {
    const u32 def_base = kAddrFighterBase[static_cast<std::size_t>(defender_slot & 3)];
    for (int s = 0; s < 4; ++s) {
        if (s == (defender_slot & 3)) continue;
        const u32 base = kAddrFighterBase[static_cast<std::size_t>(s)];
        if (bus.read8(base) == 0u) continue;
        if (bus.read32(base + kOffOppPtr) != def_base) continue;
        if (bus.read8(base + kOffStateAction) != 0x2Au) continue;
        return s;
    }
    return -1;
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
// Bold 7x9 Italic XMVSF Arcade Font for Stylish "PARRY!" Side Callout
// ============================================================================
struct Glyph7x9 {
    char ch;
    std::array<u8, 9> rows; // 7-bit wide bitmaps (bit 6 = left, bit 0 = right)
};

constexpr std::array<Glyph7x9, 21> kParryBigFont = {{
    {'P', {0x7E, 0x7F, 0x63, 0x7F, 0x7E, 0x60, 0x60, 0x60, 0x60}},
    {'A', {0x1C, 0x3E, 0x63, 0x63, 0x7F, 0x7F, 0x63, 0x63, 0x63}},
    {'R', {0x7E, 0x7F, 0x63, 0x63, 0x7E, 0x7C, 0x66, 0x63, 0x63}},
    {'Y', {0x63, 0x63, 0x63, 0x36, 0x1C, 0x1C, 0x1C, 0x1C, 0x1C}},
    {'!', {0x1C, 0x1C, 0x1C, 0x1C, 0x1C, 0x1C, 0x00, 0x1C, 0x1C}},
    {'I', {0x3E, 0x3E, 0x1C, 0x1C, 0x1C, 0x1C, 0x1C, 0x3E, 0x3E}},
    {'L', {0x60, 0x60, 0x60, 0x60, 0x60, 0x60, 0x60, 0x7F, 0x7F}},
    {'O', {0x3E, 0x7F, 0x63, 0x63, 0x63, 0x63, 0x63, 0x7F, 0x3E}},
    {'W', {0x63, 0x63, 0x63, 0x63, 0x6B, 0x7F, 0x7F, 0x77, 0x63}},
    {'X', {0x63, 0x63, 0x36, 0x1C, 0x1C, 0x1C, 0x36, 0x63, 0x63}},
    {'0', {0x3E, 0x7F, 0x63, 0x67, 0x6B, 0x73, 0x63, 0x7F, 0x3E}},
    {'1', {0x1C, 0x3C, 0x1C, 0x1C, 0x1C, 0x1C, 0x1C, 0x7F, 0x7F}},
    {'2', {0x3E, 0x7F, 0x63, 0x06, 0x1C, 0x30, 0x60, 0x7F, 0x7F}},
    {'3', {0x3E, 0x7F, 0x63, 0x06, 0x1E, 0x06, 0x63, 0x7F, 0x3E}},
    {'4', {0x0E, 0x1E, 0x36, 0x66, 0x7F, 0x7F, 0x06, 0x06, 0x06}},
    {'5', {0x7F, 0x7F, 0x60, 0x7E, 0x7F, 0x03, 0x63, 0x7F, 0x3E}},
    {'6', {0x3E, 0x7F, 0x60, 0x7E, 0x7F, 0x63, 0x63, 0x7F, 0x3E}},
    {'7', {0x7F, 0x7F, 0x03, 0x06, 0x0C, 0x18, 0x18, 0x18, 0x18}},
    {'8', {0x3E, 0x7F, 0x63, 0x7F, 0x3E, 0x63, 0x63, 0x7F, 0x3E}},
    {'9', {0x3E, 0x7F, 0x63, 0x63, 0x7F, 0x3F, 0x03, 0x7F, 0x3E}},
    {' ', {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00}},
}};

[[nodiscard]] const Glyph7x9* find_parry_glyph(char ch) noexcept {
    for (const auto& g : kParryBigFont) {
        if (g.ch == ch) return &g;
    }
    return nullptr;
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

void draw_xmvsf_parry_word(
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
    const int sheen_pos = (age - 4) * 5;

    auto sample_bit = [&](int ci, int gx, int gy) noexcept -> bool {
        if (gx < 0 || gx >= kGlyphW || gy < 0 || gy >= kGlyphH) return false;
        const Glyph7x9* gl = find_parry_glyph(text[ci]);
        if (!gl) return false;
        return ((gl->rows[static_cast<std::size_t>(gy)] >> (6 - gx)) & 1u) != 0u;
    };

    // Pass 1: 3D drop shadow + thick 2px black arcade outline
    for (int ci = 0; text[ci] != '\0'; ++ci) {
        const int cx = x0 + ci * kAdvance;
        for (int gy = 0; gy < kGlyphH; ++gy) {
            const int slant = (kGlyphH - 1 - gy) / 2;
            for (int gx = 0; gx < kGlyphW; ++gx) {
                if (!sample_bit(ci, gx, gy)) continue;
                const int px0 = cx + gx * kScale + slant;
                const int py0 = y0 + gy * kScale;
                const u8 sh_a = static_cast<u8>((static_cast<u32>(alpha) * 200u) / 255u);
                for (int dy = 0; dy < kScale; ++dy) {
                    for (int dx = 0; dx < kScale; ++dx) {
                        put_px(buf, w, h, px0 + dx + 3, py0 + dy + 3, Col4{6u, 10u, 26u, sh_a});
                    }
                }
                for (int oy = -1; oy <= kScale; ++oy) {
                    for (int ox = -1; ox <= kScale; ++ox) {
                        put_px(buf, w, h, px0 + ox, py0 + oy, Col4{8u, 8u, 16u, alpha});
                    }
                }
            }
        }
    }

    // Pass 2: Vibrant Capcom metallic gradient + animated specular sheen
    for (int ci = 0; text[ci] != '\0'; ++ci) {
        const int cx = x0 + ci * kAdvance;
        for (int gy = 0; gy < kGlyphH; ++gy) {
            const int slant = (kGlyphH - 1 - gy) / 2;
            for (int gx = 0; gx < kGlyphW; ++gx) {
                if (!sample_bit(ci, gx, gy)) continue;
                const int px0 = cx + gx * kScale + slant;
                const int py0 = y0 + gy * kScale;
                for (int dy = 0; dy < kScale; ++dy) {
                    const int row18 = gy * kScale + dy;
                    u8 r = 255u, g = 255u, b = 255u;
                    if (impact_flash) {
                        r = 255u; g = 255u; b = 255u;
                    } else if (gold_fire_palette) {
                        if (row18 <= 2) {
                            r = 255u; g = 255u; b = 220u;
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
                        put_px(buf, w, h, px0 + dx, py0 + dy, Col4{fr, fg, fb, alpha});
                    }
                }
            }
        }
    }
}

void draw_parry_speed_bars(
    std::vector<u8>& buf, int w, int h, int x0, int y0, int bar_w, bool from_left, u8 alpha) noexcept {
    const u8 bar_a = static_cast<u8>((static_cast<u32>(alpha) * 175u) / 255u);
    for (int row = 0; row < 3; ++row) {
        const int y = y0 + row;
        for (int i = 0; i < bar_w; ++i) {
            const int x = x0 + i + (2 - row);
            const int dist = from_left ? (bar_w - 1 - i) : i;
            const u8 taper_a = static_cast<u8>((static_cast<u32>(bar_a) * static_cast<u32>(dist)) /
                                               static_cast<u32>(std::max(1, bar_w)));
            const u8 r = (row == 1) ? 255u : 64u;
            const u8 g = (row == 1) ? 245u : 235u;
            const u8 b = (row == 1) ? 180u : 255u;
            put_px(buf, w, h, x, y, Col4{r, g, b, taper_a});
        }
    }
}

} // namespace

void ParrySystem::reset() noexcept {
    state_ = Snapshot{};
    state_.armed_slot = {0xFFu, 0xFFu};
}

void ParrySystem::pre_frame(MemoryBus& bus) noexcept {
    if (mode_ == ParryMode::Off) return;

    const u16 game_mode   = bus.read16(kAddrGameMode);
    const u8  round_state = bus.read8(kAddrRoundState);
    if (game_mode != 0x0008u || round_state != 0x08u) {
        // Disarm any active $147 flag cleanly outside live rounds
        for (int p = 0; p < 2; ++p) {
            const std::size_t pi = static_cast<std::size_t>(p);
            if (state_.armed_slot[pi] < 4u) {
                bus.write8(kAddrFighterBase[state_.armed_slot[pi]] + kOffAutoGuard, 0u);
                state_.armed_slot[pi] = 0xFFu;
            }
            state_.window_frames[pi] = 0u;
            state_.window_type[pi] = 0u;
            state_.cooldown_frames[pi] = 0u;
            state_.flash_timer[pi] = 0u;
            state_.release_timer[pi] = 0u;
            state_.chain_count[pi] = 0u;
            state_.chain_timer[pi] = 0u;
            state_.prev_forward[pi] = 0u;
            state_.prev_down[pi] = 0u;
            state_.parry_spr_ptr[pi] = 0u;
        }
        state_.last_triggered_mask = 0u;
        return;
    }

    const u8 ground_win = (mode_ == ParryMode::Easy) ? 15u : 10u;
    const u8 air_win    = (mode_ == ParryMode::Easy) ? 12u : 8u;
    const u8 miss_cd    = (mode_ == ParryMode::Easy) ? 6u  : 10u;

    for (int p = 0; p < 2; ++p) {
        const std::size_t pi = static_cast<std::size_t>(p);
        const int fslot = ram::point_slot(p);
        const u32 fbase = kAddrFighterBase[static_cast<std::size_t>(fslot)];

        // Clear any previously armed slot if partner tagged in
        if (state_.armed_slot[pi] < 4u && state_.armed_slot[pi] != static_cast<u8>(fslot)) {
            bus.write8(kAddrFighterBase[state_.armed_slot[pi]] + kOffAutoGuard, 0u);
            state_.armed_slot[pi] = 0xFFu;
        }

        const u8 hitstop = bus.read8(fbase + kOffHitstop);

        if (state_.flash_timer[pi] > 0u) --state_.flash_timer[pi];
        if (state_.chain_timer[pi] > 0u) {
            if (--state_.chain_timer[pi] == 0u) {
                state_.chain_count[pi] = 0u;
            }
        }
        if (state_.cooldown_frames[pi] > 0u) --state_.cooldown_frames[pi];
        // Preserve active Parry window during Hitstop / Parry Freeze ($85 > 0) so players can
        // cleanly buffer the next tap on multi-hit Super chains (authentic SF3: 3rd Strike feel).
        if (hitstop == 0u && state_.window_frames[pi] > 0u) {
            if (--state_.window_frames[pi] == 0u) {
                state_.window_type[pi] = static_cast<u8>(WindowType::None);
            }
        }

        const u16 hp = bus.read16(fbase + kOffFighterHp);
        const PlayerInput& pinp = (p == 0) ? bus.input().p1 : bus.input().p2;
        // Verified in recomp_out/ sub_012604 (012610..012620) & 00C1A8..00C1B2:
        // $A3(A6) == 1 when opponent_x >= my_x (facing RIGHT), 0 when facing LEFT.
        const bool facing_right = (bus.read8(fbase + kOffFacing) != 0u);
        const bool forward = facing_right ? pinp.right : pinp.left;
        const bool back    = facing_right ? pinp.left  : pinp.right;
        const bool down    = pinp.down;
        const bool any_atk = pinp.lp || pinp.mp || pinp.hp || pinp.lk || pinp.mk || pinp.hk;
        const bool airborne = (bus.read8(fbase + kOffPosture) == 0x04u);

        const bool edge_forward = forward && (state_.prev_forward[pi] == 0u);
        const bool edge_down    = down && (state_.prev_down[pi] == 0u);
        state_.prev_forward[pi] = forward ? 1u : 0u;
        state_.prev_down[pi]    = down ? 1u : 0u;

        // Attack button immediately cancels active Parry window so punches/kicks/specials
        // are NEVER blocked by Capcom's $147 auto-guard check in sub_012F88!
        if (any_atk || back || hp == 0u) {
            state_.window_frames[pi] = 0u;
            state_.window_type[pi] = static_cast<u8>(WindowType::None);
        } else if (state_.cooldown_frames[pi] == 0u) {
            if (edge_forward && (airborne || !down)) {
                const u8 w = airborne ? air_win : ground_win;
                state_.window_frames[pi]   = w;
                state_.window_type[pi]     = static_cast<u8>(WindowType::HighMid);
                state_.cooldown_frames[pi] = static_cast<u8>(w + miss_cd);
            } else if (edge_down && !airborne && !forward && !back) {
                state_.window_frames[pi]   = ground_win;
                state_.window_type[pi]     = static_cast<u8>(WindowType::Low);
                state_.cooldown_frames[pi] = static_cast<u8>(ground_win + miss_cd);
            }
        }

        // Snapshot pre-step HP & guard counter
        state_.pre_hp[pi]        = hp;
        state_.pre_red_hp[pi]    = bus.read16(fbase + kOffFighterRedHp);
        state_.pre_guard_cnt[pi] = bus.read8(fbase + kOffGuardCnt);

        // Arm Capcom's native $147(A6) guard eligibility hook while window is active!
        if (state_.window_frames[pi] > 0u) {
            bus.write8(fbase + kOffAutoGuard, 2u);
            state_.armed_slot[pi] = static_cast<u8>(fslot);
        } else if (state_.armed_slot[pi] == static_cast<u8>(fslot)) {
            bus.write8(fbase + kOffAutoGuard, 0u);
            state_.armed_slot[pi] = 0xFFu;
        }
    }
}

u8 ParrySystem::post_frame(MemoryBus& bus) noexcept {
    state_.last_triggered_mask = 0u;
    if (mode_ == ParryMode::Off) return 0u;

    const u16 game_mode   = bus.read16(kAddrGameMode);
    const u8  round_state = bus.read8(kAddrRoundState);
    if (game_mode != 0x0008u || round_state != 0x08u) return 0u;

    u8 max_triggered_chain = 0u;

    for (int p = 0; p < 2; ++p) {
        const std::size_t pi = static_cast<std::size_t>(p);
        const int fslot = ram::point_slot(p);
        const u32 fbase = kAddrFighterBase[static_cast<std::size_t>(fslot)];

        // Hold the SF3 extended-arm Light Punch pose cleanly throughout the 12f Parry Freeze!
        if (state_.parry_spr_ptr[pi] != 0u) {
            const u8 hs = bus.read8(fbase + kOffHitstop);
            if (hs > 0u && state_.flash_timer[pi] > 0u) {
                bus.write32(fbase + kOffSpritePtr, state_.parry_spr_ptr[pi]);
                bus.write16(fbase + kOffAnimMeta1, 0x0000u);
            } else {
                state_.parry_spr_ptr[pi] = 0u;
            }
        }

        // Crisp post-freeze guard exit: once 12-frame Parry Freeze finishes ($85 == 0),
        // release guard stun immediately so defender gets real SF3 counter-attack advantage!
        if (state_.release_timer[pi] > 0u) {
            const u8 hs = bus.read8(fbase + kOffHitstop);
            if (hs == 0u) {
                const u8 act = bus.read8(fbase + kOffStateAction);
                if (act == 0x24u || act == 0x26u) {
                    const u16 anim_t = bus.read16(fbase + kOffAnimTimer);
                    if (anim_t > 1u) bus.write16(fbase + kOffAnimTimer, 1u);
                    bus.write8(fbase + kOffGuardTimer, 0u);
                    bus.write8(fbase + kOffGuardFlag, 0u);
                    bus.write8(fbase + kOffGuardStun, 0u);
                }
                --state_.release_timer[pi];
            }
        }

        if (state_.window_frames[pi] == 0u) continue;

        // Exact frame of guard contact via sub_01576C's guard counter ($11C)
        const u8 cur_guard_cnt = bus.read8(fbase + kOffGuardCnt);
        if (cur_guard_cnt == state_.pre_guard_cnt[pi]) continue;

        // Validate SF3 High / Mid / Low / Air Parry match!
        const bool airborne   = (bus.read8(fbase + kOffPosture) == 0x04u ||
                                 bus.read8(fbase + kOffStateAction) == 0x26u);
        const u8   atk_height = static_cast<u8>(bus.read8(fbase + kOffHitHeight) & 0x0Fu);
        const auto wtype      = static_cast<WindowType>(state_.window_type[pi]);

        bool valid_parry = false;
        u8 kind = 0u; // 0 = Ground Parry, 1 = Air Parry, 2 = Low Parry
        if (airborne && wtype == WindowType::HighMid) {
            valid_parry = true;
            kind = 1u;
        } else if (wtype == WindowType::HighMid && atk_height != 0x04u) {
            // Forward parries High (0x02), Mid (0x00), Projectiles & Supers (not Low sweeps!)
            valid_parry = true;
            kind = 0u;
        } else if (wtype == WindowType::Low && atk_height != 0x02u) {
            // Down parries Low (0x04) & Mid (0x00) (not High overheads!)
            valid_parry = true;
            kind = 2u;
        }

        if (!valid_parry) {
            // Wrong height -> consume window, leave normal guard intact
            state_.window_frames[pi] = 0u;
            state_.window_type[pi] = static_cast<u8>(WindowType::None);
            continue;
        }

        // ====================================================================
        // PARRY SUCCESS!! (Authentic Street Fighter III: 3rd Strike feel)
        // ====================================================================
        // 1. Restore 100% HP & Red HP (zero damage, zero chip damage!)
        if (state_.pre_hp[pi] <= kMaxHp) {
            bus.write16(fbase + kOffFighterHp, state_.pre_hp[pi]);
            bus.write16(kAddrTeamActiveHp[pi], state_.pre_hp[pi]);
        }
        if (state_.pre_red_hp[pi] <= kMaxHp) {
            bus.write16(fbase + kOffFighterRedHp, state_.pre_red_hp[pi]);
        }

        // 2. Stand ground (cancel horizontal pushback) + SF3 Parry Freeze (12f defender)
        bus.write32(fbase + kOffVelX, 0u);
        bus.write32(fbase + kOffAccX, 0u);
        bus.write8(fbase + kOffHitstop, 12u);

        // Authentic SF3: 3rd Strike attacker freeze rule:
        // - Projectiles / beam Supers (Akuma Messatsu-Gou Hadou, Ryu Shinku Hadouken, Cyclops Optic Blast):
        //   Capcom leaves the shooter's body hitstop ($85) at 0 because the projectile entity owns the hit.
        //   NEVER freeze the shooter on projectile/beam Parries, otherwise multi-hit beams stall forever!
        // - Physical melee attacks (atk_slot >= 0 and Capcom already set opp_hs > 0 on contact):
        //   First parry grants full 16f attacker freeze (+4f punish advantage); chained multi-hit parries
        //   cap at 12f so multi-hit Supers still finish in their authentic arcade duration.
        const int atk_slot = find_attacking_slot(bus, fslot);
        if (atk_slot >= 0) {
            const u32 opp_base = kAddrFighterBase[static_cast<std::size_t>(atk_slot)];
            const u8  opp_hs   = bus.read8(opp_base + kOffHitstop);
            if (opp_hs > 0u) {
                const bool is_chain = (state_.chain_timer[pi] > 0u && state_.chain_count[pi] >= 1u);
                const u8 target_hs = is_chain ? 12u : 16u;
                if (opp_hs < target_hs) {
                    bus.write8(opp_base + kOffHitstop, target_hs);
                }
            }
        }

        // 3. Cancel blockstun so defender pops free immediately after the 12-frame Parry Freeze
        bus.write16(fbase + kOffAnimTimer, 1u);
        bus.write8(fbase + kOffGuardTimer, 0u);
        bus.write8(fbase + kOffGuardFlag, 0u);
        bus.write8(fbase + kOffGuardStun, 0u);
        bus.write8(fbase + kOffAutoGuard, 0u);
        state_.armed_slot[pi] = 0xFFu;
        state_.release_timer[pi] = 3u;

        // 4. Grant SF3 Super Combo Meter bonus (+14)
        add_super_meter(bus, p, kParryMeterBonus);

        // 5. Instant cooldown reset for Multi-Hit Super Parry chains (Evo Moment #37!)
        state_.window_frames[pi]   = 0u;
        state_.window_type[pi]     = static_cast<u8>(WindowType::None);
        state_.cooldown_frames[pi] = 0u;

        state_.chain_count[pi] = (state_.chain_timer[pi] > 0u && state_.chain_count[pi] < 99u)
            ? static_cast<u8>(state_.chain_count[pi] + 1u) : 1u;
        state_.chain_timer[pi]     = 75u;
        state_.flash_timer[pi]     = 14u;
        state_.last_parry_kind[pi] = kind;
        state_.last_triggered_mask = static_cast<u8>(state_.last_triggered_mask | (1u << p));
        ++state_.total_parries;

        // Replace generic guard pose with fighter's extended-arm Light Punch (LP) sprite (SF3 deflect look!)
        const u16 cid2 = bus.read16(fbase + kOffCharId2);
        const u32 lp_spr = resolve_lp_parry_sprite(bus, cid2, kind);
        state_.parry_spr_ptr[pi] = lp_spr;
        if (lp_spr != 0u) {
            bus.write32(fbase + kOffSpritePtr, lp_spr);
            bus.write16(fbase + kOffAnimMeta1, 0x0000u);
        }

        // Exact CPS-2 screen projection (verified via sub_01E800 / sub_01DE48 & ppu_renderer.cpp)
        // so the electric-cyan Parry ring pops right on the DEFENDER's guard hand/chest.
        const i32 world_x   = static_cast<i32>(static_cast<i16>(bus.read16(fbase + kOffPosX)));
        const i32 world_y   = static_cast<i32>(static_cast<i16>(bus.read16(fbase + kOffPosY)));
        const i32 obj_xoffs = static_cast<i32>(bus.ppu().obj_x_offset() & 0x3FFu);
        const i32 obj_yoffs = static_cast<i32>(bus.ppu().obj_y_offset() & 0x3FFu);
        i32 cam_x = 0;
        i32 cam_y = 0;
        bool has_cam = false;
        const u8 layer = bus.read8(fbase + kOffCamLayer);
        if (layer != 0u) {
            const u32 cam_ptr = bus.read32(0x01E7ECu + static_cast<u32>(layer));
            if (cam_ptr >= 0xFF0000u && cam_ptr < 0x01000000u) {
                cam_x = static_cast<i32>(static_cast<i16>(bus.read16(cam_ptr)));
                cam_y = static_cast<i32>(static_cast<i16>(bus.read16(cam_ptr + 4u)));
                has_cam = true;
            }
        }
        auto wrap10 = [](i32 v) noexcept -> i32 {
            v &= 0x3FF;
            if (v >= 0x300) v -= 0x400;
            return v;
        };
        const bool facing_right = (bus.read8(fbase + kOffFacing) != 0u);
        const i32 hand_dx = facing_right ? 12 : -12;
        const i32 chest_dy = (kind == 2u) ? -22 : -52;
        const i32 raw_x = wrap10((world_x - cam_x) + (64 - obj_xoffs));
        const i32 raw_y = wrap10((world_y - cam_y) + (16 - obj_yoffs));
        const int sx = std::clamp((raw_x - 64) + hand_dx, 24, kCps2NativeWidth - 24);
        const int sy = has_cam
            ? std::clamp((raw_y - 16) + chest_dy, 32, kCps2NativeHeight - 24)
            : std::clamp(204 - world_y + chest_dy, 32, kCps2NativeHeight - 24);
        state_.spark_x[pi] = static_cast<i16>(sx);
        state_.spark_y[pi] = static_cast<i16>(sy);

        if (state_.chain_count[pi] > max_triggered_chain) {
            max_triggered_chain = state_.chain_count[pi];
        }
    }

    return max_triggered_chain;
}

void ParrySystem::apply_palette_overrides(
    const MemoryBus& bus,
    std::span<Rgba8, kCps2PaletteColors> live_pal) const noexcept {
    if (mode_ == ParryMode::Off) return;
    if (state_.flash_timer[0] == 0u && state_.flash_timer[1] == 0u) return;

    for (int p = 0; p < 2; ++p) {
        const std::size_t pi = static_cast<std::size_t>(p);
        const u8 ft = state_.flash_timer[pi];
        if (ft == 0u) continue;

        const int fslot = ram::point_slot(p);
        const u32 pal_idx = kFighterObjPalStart[static_cast<std::size_t>(fslot)];
        const u32 base = pal_idx * 16u;
        if (base + 16u > live_pal.size()) continue;

        // Smooth SF3 electric-cyan/white glow intensity (strongest on frames 14..8, fades 7..1)
        const int blend = std::min(220, static_cast<int>(ft) * 18);
        const int inv   = 255 - blend;
        const bool peak = (ft >= 11u);
        const int tr = peak ? 225 : 70;
        const int tg = peak ? 250 : 215;
        const int tb = 255;

        for (u32 c = 0u; c < 15u; ++c) {
            Rgba8& px = live_pal[base + c];
            px.r = static_cast<u8>((px.r * inv + tr * blend) / 255);
            px.g = static_cast<u8>((px.g * inv + tg * blend) / 255);
            px.b = static_cast<u8>((px.b * inv + tb * blend) / 255);
        }
    }
}

bool ParrySystem::needs_overlay() const noexcept {
    if (mode_ == ParryMode::Off) return false;
    return state_.chain_timer[0] > 0u || state_.chain_timer[1] > 0u;
}

void ParrySystem::render_overlay_rgba(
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
        const std::size_t pi = static_cast<std::size_t>(p);

        // Stylish XMVSF-grade "PARRY!" / "AIR PARRY!" / "LOW PARRY!" / "2X PARRY!" arcade callout
        // (Guard ring VFX is spawned natively in CPS-2 OBJ RAM via Capcom's sub_06B7F2!)
        if (state_.chain_timer[pi] == 0u || state_.chain_count[pi] == 0u) continue;

        const int age = 75 - static_cast<int>(state_.chain_timer[pi]);
        const u8 alpha = (state_.chain_timer[pi] < 14u)
            ? static_cast<u8>((static_cast<u32>(state_.chain_timer[pi]) * 255u) / 14u)
            : 255u;

        // Snappy 6-frame slide-in from the player's hit-counter side edge
        const int slide = (age < 6) ? ((6 - age) * (6 - age) * 2) : 0;
        const int word_parry_w = 6 * 16 + 4; // "PARRY!" = 6 glyphs * 16px + italic slant
        const int base_y = 66;               // XMVSF hit-counter side zone (below 3v3 life bars)
        const int base_x = (p == 0)
            ? (ox + 12 - slide)
            : (ox + kCps2NativeWidth - 12 - word_parry_w + slide);

        char top_line[16]{};
        if (state_.chain_count[pi] > 1u) {
            std::snprintf(top_line, sizeof(top_line), "%uX", static_cast<unsigned>(state_.chain_count[pi]));
        } else if (state_.last_parry_kind[pi] == 1u) {
            std::snprintf(top_line, sizeof(top_line), "AIR");
        } else if (state_.last_parry_kind[pi] == 2u) {
            std::snprintf(top_line, sizeof(top_line), "LOW");
        }

        const bool has_top = (top_line[0] != '\0');
        const bool hot_chain = (state_.chain_count[pi] >= 3u);

        if (has_top) {
            draw_parry_speed_bars(out_rgba, canvas_w, canvas_h, base_x - 2, base_y + 17, word_parry_w + 8, p == 0, alpha);
            draw_parry_speed_bars(out_rgba, canvas_w, canvas_h, base_x - 4, base_y + 39, word_parry_w + 4, p == 0, alpha);
            draw_xmvsf_parry_word(out_rgba, canvas_w, canvas_h, base_x + 8, base_y,      top_line, true,      age, alpha);
            draw_xmvsf_parry_word(out_rgba, canvas_w, canvas_h, base_x,     base_y + 20, "PARRY!", hot_chain, age, alpha);
        } else {
            draw_parry_speed_bars(out_rgba, canvas_w, canvas_h, base_x - 4, base_y + 27, word_parry_w + 8, p == 0, alpha);
            draw_xmvsf_parry_word(out_rgba, canvas_w, canvas_h, base_x,     base_y + 8,  "PARRY!", false,     age, alpha);
        }
    }
}

} // namespace xmvsf::hal
