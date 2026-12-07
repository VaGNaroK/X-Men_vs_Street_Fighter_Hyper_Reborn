#include "xmvsf/hal/parry_system.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdio>
#include <string>

namespace xmvsf::hal {

namespace {

// ============================================================================
// Verified XMVSF (Euro 961023) CPS-2 Work RAM Addresses (A5 = 0xFF8000)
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
constexpr u32 kOffTaggedOut    = 0x0220u; // byte: 0 = active on-screen, !=0 = tagged out

constexpr u16 kMaxHp           = 0x0090u; // 144
constexpr u16 kSuperLevelCap   = 0x0090u; // 144
constexpr u8  kMaxSuperStock   = 3u;
constexpr u16 kParryMeterBonus = 14u;     // +14 Super meter per Parry (~10% of a stock)

[[nodiscard]] int find_active_fighter_slot(const MemoryBus& bus, int team) noexcept {
    const int s0 = team & 1;
    const int s1 = 2 + (team & 1);
    if (bus.read8(kAddrFighterBase[static_cast<std::size_t>(s0)] + kOffTaggedOut) == 0u) return s0;
    if (bus.read8(kAddrFighterBase[static_cast<std::size_t>(s1)] + kOffTaggedOut) == 0u) return s1;
    return s0;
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
// Compact 5x7 Arcade Font & Spark Drawing for SF3 "PARRY!" Callout
// ============================================================================
struct Glyph5 {
    char ch;
    std::array<u8, 7> rows;
};

constexpr std::array<Glyph5, 32> kParryFont = {{
    {' ', {0x00,0x00,0x00,0x00,0x00,0x00,0x00}},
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
    {'C', {0x0E,0x11,0x10,0x10,0x10,0x11,0x0E}},
    {'E', {0x1F,0x10,0x10,0x1E,0x10,0x10,0x1F}},
    {'H', {0x11,0x11,0x11,0x1F,0x11,0x11,0x11}},
    {'I', {0x0E,0x04,0x04,0x04,0x04,0x04,0x0E}},
    {'J', {0x07,0x02,0x02,0x02,0x12,0x12,0x0C}},
    {'L', {0x10,0x10,0x10,0x10,0x10,0x10,0x1F}},
    {'O', {0x0E,0x11,0x11,0x11,0x11,0x11,0x0E}},
    {'P', {0x1E,0x11,0x11,0x1E,0x10,0x10,0x10}},
    {'R', {0x1E,0x11,0x11,0x1E,0x14,0x12,0x11}},
    {'S', {0x0F,0x10,0x10,0x0E,0x01,0x01,0x1E}},
    {'T', {0x1F,0x04,0x04,0x04,0x04,0x04,0x04}},
    {'U', {0x11,0x11,0x11,0x11,0x11,0x11,0x0E}},
    {'W', {0x11,0x11,0x11,0x15,0x15,0x1B,0x11}},
    {'X', {0x11,0x11,0x0A,0x04,0x0A,0x11,0x11}},
    {'Y', {0x11,0x11,0x0A,0x04,0x04,0x04,0x04}},
    {'+', {0x00,0x04,0x04,0x1F,0x04,0x04,0x00}},
    {'-', {0x00,0x00,0x00,0x1F,0x00,0x00,0x00}},
    {'B', {0x1E,0x11,0x11,0x1E,0x11,0x11,0x1E}},
    {'D', {0x1C,0x12,0x11,0x11,0x11,0x12,0x1C}},
}};

const std::array<u8, 7>& glyph5(char raw) noexcept {
    const char ch = static_cast<char>(std::toupper(static_cast<unsigned char>(raw)));
    for (const auto& g : kParryFont) {
        if (g.ch == ch) return g.rows;
    }
    return kParryFont[0].rows;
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
    const Col4 sh{6, 12, 28, 240};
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

void draw_parry_ring(std::vector<u8>& buf, int w, int h, int cx, int cy, int radius, u8 alpha) noexcept {
    if (radius <= 0 || alpha == 0u) return;
    const int r2_outer = radius * radius;
    const int r_in = std::max(0, radius - 3);
    const int r2_inner = r_in * r_in;
    const Col4 cyan{88, 232, 255, alpha};
    const Col4 white{235, 252, 255, alpha};
    for (int dy = -radius; dy <= radius; ++dy) {
        for (int dx = -radius; dx <= radius; ++dx) {
            const int d2 = dx * dx + dy * dy;
            if (d2 <= r2_outer && d2 >= r2_inner) {
                put_px(buf, w, h, cx + dx, cy + dy, (d2 >= r2_outer - radius) ? white : cyan);
            }
        }
    }
    // Crisp 4-point SF3 cross-flare rays
    const int ray = radius + 6;
    for (int k = -ray; k <= ray; ++k) {
        const u8 ra = static_cast<u8>((static_cast<u32>(alpha) * static_cast<u32>(ray + 1 - std::abs(k))) / static_cast<u32>(ray + 1));
        put_px(buf, w, h, cx + k, cy, Col4{220, 250, 255, ra});
        put_px(buf, w, h, cx, cy + k, Col4{220, 250, 255, ra});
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
        }
        return;
    }

    const u8 ground_win = (mode_ == ParryMode::Easy) ? 15u : 10u;
    const u8 air_win    = (mode_ == ParryMode::Easy) ? 12u : 8u;
    const u8 miss_cd    = (mode_ == ParryMode::Easy) ? 6u  : 10u;

    for (int p = 0; p < 2; ++p) {
        const std::size_t pi = static_cast<std::size_t>(p);
        const int fslot = find_active_fighter_slot(bus, p);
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
    if (mode_ == ParryMode::Off) return 0u;

    const u16 game_mode   = bus.read16(kAddrGameMode);
    const u8  round_state = bus.read8(kAddrRoundState);
    if (game_mode != 0x0008u || round_state != 0x08u) return 0u;

    u8 max_triggered_chain = 0u;

    for (int p = 0; p < 2; ++p) {
        const std::size_t pi = static_cast<std::size_t>(p);
        const int fslot = find_active_fighter_slot(bus, p);
        const u32 fbase = kAddrFighterBase[static_cast<std::size_t>(fslot)];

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

        // 2. Stand ground (cancel horizontal pushback) + SF3 Parry Freeze (12f def / 16f atk)
        bus.write32(fbase + kOffVelX, 0u);
        bus.write32(fbase + kOffAccX, 0u);
        bus.write8(fbase + kOffHitstop, 12u);

        // Freeze the fighter that actually landed the blow — the opponent Point, or their MvC2
        // Assist when the Assist is the attacker (so parrying Assists gives real frame advantage).
        const int atk_slot = find_attacking_slot(bus, fslot);
        const int opp_slot = (atk_slot >= 0) ? atk_slot : find_active_fighter_slot(bus, 1 - p);
        const u32 opp_base = kAddrFighterBase[static_cast<std::size_t>(opp_slot)];
        const u8  opp_hs   = bus.read8(opp_base + kOffHitstop);
        if (opp_hs < 16u) {
            bus.write8(opp_base + kOffHitstop, 16u);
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
        ++state_.total_parries;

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

        const int fslot = find_active_fighter_slot(bus, p);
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
    return state_.chain_timer[0] > 0u || state_.chain_timer[1] > 0u ||
           state_.flash_timer[0] > 0u || state_.flash_timer[1] > 0u;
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

        // 1. Expanding SF3 electric-cyan Parry Ring + Cross-Spark on the fighter
        if (state_.flash_timer[pi] > 0u) {
            const int age = 14 - static_cast<int>(state_.flash_timer[pi]);
            const int radius = 6 + age * 2;
            const u8 alpha = static_cast<u8>(std::clamp(255 - age * 18, 40, 255));
            draw_parry_ring(out_rgba, canvas_w, canvas_h, ox + state_.spark_x[pi], state_.spark_y[pi], radius, alpha);
        }

        // 2. Iconic SF3 "PARRY!" / "AIR PARRY!" / "LOW PARRY!" / "3X PARRY!" arcade callout
        if (state_.chain_timer[pi] > 0u && state_.chain_count[pi] > 0u) {
            char label[32]{};
            if (state_.chain_count[pi] > 1u) {
                std::snprintf(label, sizeof(label), "%uX PARRY!", static_cast<unsigned>(state_.chain_count[pi]));
            } else if (state_.last_parry_kind[pi] == 1u) {
                std::snprintf(label, sizeof(label), "AIR PARRY!");
            } else if (state_.last_parry_kind[pi] == 2u) {
                std::snprintf(label, sizeof(label), "LOW PARRY!");
            } else {
                std::snprintf(label, sizeof(label), "PARRY!");
            }
            const std::string txt(label);
            const int bw = static_cast<int>(txt.size()) * 6 + 10;
            const int bx = (p == 0) ? (ox + 16) : (ox + kCps2NativeWidth - 16 - bw);
            const int by = 48;
            const u8 fade = (state_.chain_timer[pi] < 15u)
                ? static_cast<u8>((state_.chain_timer[pi] * 255u) / 15u) : 255u;

            fill_rect(out_rgba, canvas_w, canvas_h, bx, by, bw, 13, Col4{8, 22, 54, static_cast<u8>((fade * 215u) / 255u)});
            stroke_rect(out_rgba, canvas_w, canvas_h, bx, by, bw, 13, Col4{72, 232, 255, fade});
            const Col4 fg = (state_.chain_count[pi] >= 3u)
                ? Col4{255, 240, 96, fade} : Col4{136, 248, 255, fade};
            draw_str5(out_rgba, canvas_w, canvas_h, bx + 5, by + 3, txt, fg);
        }
    }
}

} // namespace xmvsf::hal
