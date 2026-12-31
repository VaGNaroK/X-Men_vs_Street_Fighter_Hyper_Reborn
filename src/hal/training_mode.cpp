#include "xmvsf/hal/training_mode.hpp"
#include "xmvsf/hal/arcade_text.hpp"
#include "xmvsf/hal/ppu_regs.hpp"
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
constexpr u32 kAddrRoundState    = 0xFF5000u; // -$3000(A5): 0x08 = active live fight
constexpr u32 kAddrTimerBcd      = 0xFF5008u; // -$2FF8(A5): Round timer BCD (0x99 = 99s, verified 00A4AC)
constexpr u32 kAddrTimerSub      = 0xFF5009u; // -$2FF7(A5): Timer sub-second frame counter (0x28, verified 00A4B2)
constexpr u32 kAddrInGame        = 0xFF5100u; // -$2F00(A5): 0 = Attract/Intro/Title, 1 = active human game
constexpr u32 kAddrActivePlayers = 0xFF5101u; // -$2EFF(A5): bit 0 = P1 joined, bit 1 = P2 joined (0 in Attract/Intro)
constexpr u32 kAddrGameMode      = 0xFF5104u; // -$2EFC(A5): 0x08 = Battle
constexpr std::array<u32, 4> kAddrFighterBase = {0xFF4000u, 0xFF4400u, 0xFF4800u, 0xFF4C00u};
constexpr std::array<u32, 2> kAddrTeamActiveHp = {0xFF5040u, 0xFF5044u};

// Fighter struct offsets verified from recomp_out/
constexpr u32 kOffHurtState    = 0x0006u; // word: 0x08 / 0x0C = hurt / dizzy
constexpr u32 kOffPosX         = 0x000Cu; // word: signed world X
constexpr u32 kOffPosY         = 0x0010u; // word: signed world Y
constexpr u32 kOffCamLayer     = 0x0030u; // byte: camera layer index into 0x01E7EC
constexpr u32 kOffSpriteFlip   = 0x004Bu; // byte: bit0 = 1 facing right, bit1 = vertical flip (runtime-verified 961004)
constexpr u32 kOffAttackBoxIdx = 0x0060u; // word: active attack hitbox flag
constexpr u32 kOffBoxGeomTbl   = 0x006Cu; // long: ROM 8-byte box geometry table (0x356000..)
constexpr u32 kOffBoxHitIdx    = 0x0070u; // word: 1st Attack Hitbox index (nonzero only on active frames)
constexpr u32 kOffBoxHitIdx2   = 0x0072u; // word: 2nd Attack Hitbox index (bit15 = throw range, not a hitbox)
constexpr u32 kOffBoxHurtHead  = 0x0074u; // word: Head Hurtbox index
constexpr u32 kOffBoxHurtBody  = 0x0076u; // word: Body Hurtbox index
constexpr u32 kOffBoxHurtLegs  = 0x0078u; // word: Legs Hurtbox index
constexpr u32 kOffBoxHurtExtra = 0x007Au; // word: 4th Hurtbox index (bits 13/14 flags; mask 0x1FFF)
constexpr u32 kOffBoxPushIdx   = 0x007Cu; // word: Pushbox index (posture-dependent, 0 when downed)
constexpr u32 kOffCanHit       = 0x0082u; // byte: attack-box enable (0x80 in practice)
constexpr u32 kOffCanBeHit     = 0x0083u; // byte: hurtbox enable (0 = invincible this frame)
constexpr u32 kOffAttackPhase  = 0x0064u; // byte: 0x80 = attack startup/active, 0x40 = recovery (runtime-verified 961004)
constexpr u32 kOffHitstop      = 0x0085u; // byte: hitstop freeze timer (0 = not frozen)
constexpr u32 kOffActionState  = 0x00A0u; // byte: action (00 stand, 02 walk, 0C crouch, 28 attack, 36 hit, ...)
constexpr u32 kOffPosture      = 0x00A4u; // byte: 0x06 = downed
constexpr u32 kOffHitstun      = 0x00D5u; // byte: !=0 when in hitstun
constexpr u32 kOffGuardFlag    = 0x00F1u; // byte: !=0 when in guardstun
constexpr u32 kOffFighterHp    = 0x0210u; // word: real green HP (0..144)
constexpr u32 kOffSuperGauge   = 0x0212u; // word: 0..143
constexpr u32 kOffSuperLevel   = 0x0214u; // byte: 0..3
constexpr u32 kOffFighterRedHp = 0x021Au; // word: red recoverable HP cap (0..144)

constexpr u16 kMaxHp           = 0x0090u; // 144
constexpr u16 kSafetyFloorHp   = 56u;     // Refill before step_frame if below this so no hit can KO
constexpr u16 kRegenDelayFrames = 45u;    // ~0.75s out of hitstun before smoothly regenerating HP
constexpr u16 kRegenRatePerFrame = 6u;    // +6 HP/frame smooth refill (~0.3s to 100%)
constexpr u8  kMaxSuperStock   = 3u;

[[nodiscard]] bool is_fighter_busy(const MemoryBus& bus, u32 fbase) noexcept {
    if (bus.read8(fbase + kOffHitstun) != 0u) return true;
    if (bus.read8(fbase + kOffGuardFlag) != 0u) return true;
    if (bus.read8(fbase + kOffPosture) == 0x06u) return true;
    const u16 hurt = bus.read16(fbase + kOffHurtState);
    return (hurt == 0x0008u || hurt == 0x000Cu);
}

[[nodiscard]] bool can_act(const MemoryBus& bus, u32 fbase) noexcept {
    if (bus.read16(fbase + kOffHurtState) != 0u) return false;
    if (bus.read8(fbase + kOffHitstun) != 0u) return false;
    const u8 action = bus.read8(fbase + kOffActionState);
    return action == 0x00u || action == 0x02u || action == 0x0Cu || action == 0x24u || action == 0x26u;
}

void set_fighter_full_hp(MemoryBus& bus, int slot, int team, bool sync_hud) noexcept {
    const u32 fbase = kAddrFighterBase[static_cast<std::size_t>(slot)];
    bus.write16(fbase + kOffFighterHp, kMaxHp);
    bus.write16(fbase + kOffFighterRedHp, kMaxHp);
    if (sync_hud) {
        bus.write16(kAddrTeamActiveHp[static_cast<std::size_t>(team & 1)], kMaxHp);
    }
}

// ============================================================================
// Compact 5x7 Arcade Pixel Font for Bottom-Center Training HUD
// ============================================================================
struct Glyph5 {
    char ch;
    std::array<u8, 7> rows;
};

constexpr std::array<Glyph5, 39> kTrainFont = {{
    {' ', {0x00,0x00,0x00,0x00,0x00,0x00,0x00}},
    {':', {0x00,0x04,0x00,0x00,0x00,0x04,0x00}},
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
    {'D', {0x1C,0x12,0x11,0x11,0x11,0x12,0x1C}},
    {'E', {0x1F,0x10,0x10,0x1E,0x10,0x10,0x1F}},
    {'F', {0x1F,0x10,0x10,0x1E,0x10,0x10,0x10}},
    {'G', {0x0E,0x11,0x10,0x17,0x11,0x11,0x0E}},
    {'H', {0x11,0x11,0x11,0x1F,0x11,0x11,0x11}},
    {'I', {0x0E,0x04,0x04,0x04,0x04,0x04,0x0E}},
    {'L', {0x10,0x10,0x10,0x10,0x10,0x10,0x1F}},
    {'M', {0x11,0x1B,0x15,0x15,0x11,0x11,0x11}},
    {'N', {0x11,0x19,0x15,0x13,0x11,0x11,0x11}},
    {'O', {0x0E,0x11,0x11,0x11,0x11,0x11,0x0E}},
    {'P', {0x1E,0x11,0x11,0x1E,0x10,0x10,0x10}},
    {'R', {0x1E,0x11,0x11,0x1E,0x14,0x12,0x11}},
    {'S', {0x0F,0x10,0x10,0x0E,0x01,0x01,0x1E}},
    {'T', {0x1F,0x04,0x04,0x04,0x04,0x04,0x04}},
    {'U', {0x11,0x11,0x11,0x11,0x11,0x11,0x0E}},
    {'+', {0x00,0x04,0x04,0x1F,0x04,0x04,0x00}},
    {'-', {0x00,0x00,0x00,0x1F,0x00,0x00,0x00}},
    {'/', {0x01,0x02,0x02,0x04,0x08,0x08,0x10}},
    {'X', {0x11,0x11,0x0A,0x04,0x0A,0x11,0x11}},
    {'B', {0x1E,0x11,0x11,0x1E,0x11,0x11,0x1E}},
    {'C', {0x0E,0x11,0x10,0x10,0x10,0x11,0x0E}},
    {'K', {0x11,0x12,0x14,0x18,0x14,0x12,0x11}},
    {'V', {0x11,0x11,0x11,0x11,0x11,0x0A,0x04}},
    {'W', {0x11,0x11,0x11,0x15,0x15,0x1B,0x11}},
    {'Y', {0x11,0x11,0x0A,0x04,0x04,0x04,0x04}},
    {'.', {0x00,0x00,0x00,0x00,0x00,0x00,0x04}},
}};

const std::array<u8, 7>& glyph5(char raw) noexcept {
    const char ch = static_cast<char>(std::toupper(static_cast<unsigned char>(raw)));
    for (const auto& g : kTrainFont) {
        if (g.ch == ch) return g.rows;
    }
    return kTrainFont[0].rows;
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
    const Col4 sh{6, 12, 24, 235};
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

void draw_dir_icon(std::vector<u8>& buf, int w, int h, int x, int y, u8 dir_mask) noexcept {
    // 7x7 directional arrow icon (bit0=R, bit1=L, bit2=D, bit3=U)
    const bool r = (dir_mask & 1u) != 0u;
    const bool l = (dir_mask & 2u) != 0u;
    const bool d = (dir_mask & 4u) != 0u;
    const bool u = (dir_mask & 8u) != 0u;
    const Col4 bg{18, 28, 52, 220};
    const Col4 fg = (dir_mask == 0u) ? Col4{110, 128, 156, 210} : Col4{255, 232, 92, 255};
    fill_rect(buf, w, h, x, y, 7, 7, bg);
    if (dir_mask == 0u) {
        fill_rect(buf, w, h, x + 2, y + 2, 3, 3, fg); // Neutral dot
        return;
    }
    const int dx = (r ? 1 : 0) - (l ? 1 : 0);
    const int dy = (d ? 1 : 0) - (u ? 1 : 0);
    // Shaft from center (3,3) toward tip (3+2*dx, 3+2*dy) + arrowhead pixels
    put_px(buf, w, h, x + 3 - dx, y + 3 - dy, fg);
    put_px(buf, w, h, x + 3,      y + 3,      fg);
    put_px(buf, w, h, x + 3 + dx, y + 3 + dy, fg);
    put_px(buf, w, h, x + 3 + 2 * dx, y + 3 + 2 * dy, fg);
    if (dx != 0 && dy == 0) {
        put_px(buf, w, h, x + 3 + dx, y + 2, fg);
        put_px(buf, w, h, x + 3 + dx, y + 4, fg);
    } else if (dy != 0 && dx == 0) {
        put_px(buf, w, h, x + 2, y + 3 + dy, fg);
        put_px(buf, w, h, x + 4, y + 3 + dy, fg);
    } else {
        put_px(buf, w, h, x + 3 + 2 * dx, y + 3 + dy, fg);
        put_px(buf, w, h, x + 3 + dx,     y + 3 + 2 * dy, fg);
    }
}

[[nodiscard]] u16 pack_dummy_input(const PlayerInput& p) noexcept {
    u16 b = 0u;
    if (p.right)   b |= 1u << 0;
    if (p.left)    b |= 1u << 1;
    if (p.down)    b |= 1u << 2;
    if (p.up)      b |= 1u << 3;
    if (p.lp)      b |= 1u << 4;
    if (p.mp)      b |= 1u << 5;
    if (p.hp)      b |= 1u << 6;
    if (p.lk)      b |= 1u << 7;
    if (p.mk)      b |= 1u << 8;
    if (p.hk)      b |= 1u << 9;
    if (p.assist1) b |= 1u << 12;
    if (p.assist2) b |= 1u << 13;
    return b;
}

[[nodiscard]] PlayerInput unpack_dummy_input(u16 b) noexcept {
    PlayerInput p{};
    p.right   = (b & (1u << 0)) != 0u;
    p.left    = (b & (1u << 1)) != 0u;
    p.down    = (b & (1u << 2)) != 0u;
    p.up      = (b & (1u << 3)) != 0u;
    p.lp      = (b & (1u << 4)) != 0u;
    p.mp      = (b & (1u << 5)) != 0u;
    p.hp      = (b & (1u << 6)) != 0u;
    p.lk      = (b & (1u << 7)) != 0u;
    p.mk      = (b & (1u << 8)) != 0u;
    p.hk      = (b & (1u << 9)) != 0u;
    p.assist1 = (b & (1u << 12)) != 0u;
    p.assist2 = (b & (1u << 13)) != 0u;
    return p;
}

} // namespace

void TrainingSystem::reset() noexcept {
    state_ = Snapshot{};
    history_ = {};
    history_count_ = 0u;
    box_count_ = 0u;
    fd_ = FrameDataInfo{};
    fd_prev_p1_atk_ = false;
    fd_saw_active_ = false;
    fd_saw_p2_stun_ = false;
    fd_tracking_ = false;
    fd_cur_startup_ = 0u;
    fd_cur_active_ = 0u;
    fd_tick_ = 0;
    fd_p1_done_ = -1;
    fd_p2_done_ = -1;
    dummy_state_ = DummyState::Idle;
    dummy_lens_.fill(0u);
    dummy_playing_slot_ = 0u;
    dummy_loop_gap_ = 0u;
    dummy_pos_ = 0u;
    slot_toast_timer_ = 0u;
}

std::size_t TrainingSystem::dummy_recorded_frames() const noexcept {
    if (dummy_slot_mode_ == DummySlotMode::Random) {
        std::size_t total = 0u;
        for (std::size_t s = 0u; s < kDummySlotCount; ++s) total += dummy_lens_[s];
        return total;
    }
    return dummy_lens_[static_cast<std::size_t>(dummy_slot_mode_)];
}

void TrainingSystem::set_dummy_slot_mode(DummySlotMode m) noexcept {
    dummy_slot_mode_ = m;
    if (m != DummySlotMode::Random) {
        dummy_playing_slot_ = static_cast<u8>(m);
    }
    slot_toast_timer_ = 90u;
}

void TrainingSystem::cycle_dummy_slot_mode() noexcept {
    const u8 next = static_cast<u8>((static_cast<u8>(dummy_slot_mode_) + 1u) % 4u);
    set_dummy_slot_mode(static_cast<DummySlotMode>(next));
}

u8 TrainingSystem::pick_next_playback_slot() noexcept {
    if (dummy_slot_mode_ != DummySlotMode::Random) {
        const u8 s = static_cast<u8>(dummy_slot_mode_);
        return (dummy_lens_[s] > 0u) ? s : 0xFFu;
    }
    std::array<u8, kDummySlotCount> avail{};
    u8 count = 0u;
    for (u8 s = 0u; s < static_cast<u8>(kDummySlotCount); ++s) {
        if (dummy_lens_[s] > 0u) avail[count++] = s;
    }
    if (count == 0u) return 0xFFu;
    state_.dummy_rng = state_.dummy_rng * 1664525u + 1013904223u;
    return avail[(state_.dummy_rng >> 16u) % count];
}

void TrainingSystem::toggle_dummy_record() noexcept {
    if (mode_ == TrainingMode::Off) return;
    if (dummy_state_ == DummyState::Recording) {
        dummy_state_ = DummyState::Idle;
        dummy_pos_ = 0u;
        dummy_loop_gap_ = 0u;
    } else {
        u8 target = 0u;
        if (dummy_slot_mode_ != DummySlotMode::Random) {
            target = static_cast<u8>(dummy_slot_mode_);
        } else {
            // In Random mode, pick the first empty slot (or Slot 1 if all are populated)
            for (u8 s = 0u; s < static_cast<u8>(kDummySlotCount); ++s) {
                if (dummy_lens_[s] == 0u) { target = s; break; }
            }
        }
        dummy_playing_slot_ = target;
        dummy_lens_[target] = 0u;
        dummy_pos_ = 0u;
        dummy_loop_gap_ = 0u;
        dummy_state_ = DummyState::Recording;
    }
}

void TrainingSystem::toggle_dummy_playback(bool loop) noexcept {
    if (mode_ == TrainingMode::Off) return;
    if (dummy_state_ == DummyState::Idle) {
        const u8 slot = pick_next_playback_slot();
        if (slot == 0xFFu) return;
        dummy_playing_slot_ = slot;
        dummy_state_ = loop ? DummyState::Looping : DummyState::Playing;
        dummy_pos_ = 0u;
        dummy_loop_gap_ = 0u;
    } else {
        dummy_state_ = DummyState::Idle;
        dummy_pos_ = 0u;
        dummy_loop_gap_ = 0u;
    }
}

bool TrainingSystem::reset_positions(MemoryBus& bus, TrainingResetPos pos) noexcept {
    if (mode_ == TrainingMode::Off) return false;
    const u16 game_mode      = bus.read16(kAddrGameMode);
    const u8  round_state    = bus.read8(kAddrRoundState);
    const u8  in_game        = bus.read8(kAddrInGame);
    const bool fighters_live = (bus.read8(kAddrFighterBase[0]) != 0u && bus.read8(kAddrFighterBase[1]) != 0u);
    if (game_mode != 0x0008u || round_state != 0x08u || in_game != 1u || !fighters_live) {
        return false;
    }

    const u32 p1_base = kAddrFighterBase[static_cast<std::size_t>(ram::point_slot(0))];
    const u32 p2_base = kAddrFighterBase[static_cast<std::size_t>(ram::point_slot(1))];
    const i32 cx = static_cast<i32>(state_.arena_center_x);
    const i32 gy = static_cast<i32>(state_.arena_ground_y);
    const i32 left_wall  = std::max<i32>(0x0040, cx - 224);
    const i32 right_wall = cx + 224;

    i32 p1_x = cx - 64;
    i32 p2_x = cx + 64;
    u8 p1_flip = 1u; // facing right
    u8 p2_flip = 0u; // facing left
    u8 toast_kind = 1u;

    if (pos == TrainingResetPos::LeftCorner) {
        p2_x = left_wall + 24;
        p1_x = left_wall + 96;
        p1_flip = 0u; // P1 faces left toward cornered P2
        p2_flip = 1u; // P2 faces right out of corner
        toast_kind = 2u;
    } else if (pos == TrainingResetPos::RightCorner) {
        p2_x = right_wall - 24;
        p1_x = right_wall - 96;
        p1_flip = 1u; // P1 faces right toward cornered P2
        p2_flip = 0u; // P2 faces left out of corner
        toast_kind = 3u;
    }

    auto reset_fighter = [&](u32 fbase, i32 nx, u8 flip) noexcept {
        bus.write16(fbase + kOffPosX, static_cast<u16>(static_cast<i16>(nx)));
        bus.write16(fbase + kOffPosY, static_cast<u16>(static_cast<i16>(gy)));
        const u8 old_flip = bus.read8(fbase + kOffSpriteFlip);
        bus.write8(fbase + kOffSpriteFlip, static_cast<u8>((old_flip & 0xFEu) | (flip & 1u)));
        // Clear velocity & hit/guard stun so reset feels crisp and instant
        bus.write32(fbase + 0x0014u, 0u);
        bus.write32(fbase + 0x0018u, 0u);
        bus.write8(fbase + kOffHitstun, 0u);
        bus.write8(fbase + kOffGuardFlag, 0u);
    };
    reset_fighter(p1_base, p1_x, p1_flip);
    reset_fighter(p2_base, p2_x, p2_flip);

    // Restore full HP for both teams (and 3v3 bench) + clear combo/guard counters
    for (int team = 0; team < 2; ++team) {
        set_fighter_full_hp(bus, ram::point_slot(team), team, true);
        set_fighter_full_hp(bus, ram::partner_slot(team), team, false);
        if (teams_ != nullptr) {
            (void)teams_->refill_bench_hp(team);
        }
        if (mode_ == TrainingMode::Full) {
            const u32 tb = kAddrFighterBase[static_cast<std::size_t>(team)];
            bus.write8(tb + kOffSuperLevel, kMaxSuperStock);
            bus.write16(tb + kOffSuperGauge, 0u);
        }
    }

    state_.pre_hp = {kMaxHp, kMaxHp};
    state_.pre_partner_hp = {kMaxHp, kMaxHp};
    state_.idle_frames = {0u, 0u};
    state_.idle_frames_partner = {0u, 0u};
    state_.p2_combo_dmg = 0u;
    state_.p2_last_combo_dmg = 0u;
    state_.p2_last_hit_dmg = 0u;
    state_.dmg_display_timer = 0u;
    state_.guard_armed = 0u;
    state_.reset_toast_kind = toast_kind;
    state_.reset_toast_timer = 90u;
    return true;
}

void TrainingSystem::apply_dummy_pre(MemoryBus& bus) noexcept {
    if (mode_ == TrainingMode::Off) return;
    const u16 game_mode   = bus.read16(kAddrGameMode);
    const u8  round_state = bus.read8(kAddrRoundState);
    const u8  in_game     = bus.read8(kAddrInGame);
    if (game_mode != 0x0008u || round_state != 0x08u || in_game != 1u) return;

    dummy_applied_this_frame_ = true;
    if (dummy_state_ == DummyState::Recording) {
        auto& buf = dummy_slots_[dummy_playing_slot_];
        auto& len = dummy_lens_[dummy_playing_slot_];
        if (len < kDummyMaxFrames) {
            const PlayerInput rec = bus.input().p1;
            buf[len++] = pack_dummy_input(rec);
            // Redirect P1 controls to P2 while recording so the player drives the dummy directly.
            bus.input().p2 = rec;
            bus.input().p1 = PlayerInput{};
        } else {
            dummy_state_ = DummyState::Idle;
            dummy_pos_ = 0u;
        }
        return;
    }

    if (dummy_state_ == DummyState::Playing || dummy_state_ == DummyState::Looping) {
        if (dummy_loop_gap_ > 0u) {
            --dummy_loop_gap_;
            bus.input().p2 = PlayerInput{};
            return;
        }
        const std::size_t len = dummy_lens_[dummy_playing_slot_];
        if (len == 0u) {
            dummy_state_ = DummyState::Idle;
            return;
        }
        if (dummy_pos_ >= len) {
            if (dummy_state_ == DummyState::Looping) {
                dummy_pos_ = 0u;
                if (dummy_slot_mode_ == DummySlotMode::Random) {
                    const u8 next_s = pick_next_playback_slot();
                    if (next_s == 0xFFu) {
                        dummy_state_ = DummyState::Idle;
                        return;
                    }
                    dummy_playing_slot_ = next_s;
                    dummy_loop_gap_ = 20u; // Brief reaction window between random mix-up loops
                    bus.input().p2 = PlayerInput{};
                    return;
                }
            } else {
                dummy_state_ = DummyState::Idle;
                dummy_pos_ = 0u;
                return;
            }
        }
        bus.input().p2 = unpack_dummy_input(dummy_slots_[dummy_playing_slot_][dummy_pos_++]);
        return;
    }

    // Spec 026: Auto-Block (DummyGuardMode::Always / AfterFirstHit) when Dummy is Idle & P2 has no manual input
    if (guard_mode_ != DummyGuardMode::Off && pack_dummy_input(bus.input().p2) == 0u) {
        const u32 p1_base = kAddrFighterBase[static_cast<std::size_t>(ram::point_slot(0))];
        const u32 p2_base = kAddrFighterBase[static_cast<std::size_t>(ram::point_slot(1))];
        if (bus.read8(p1_base) != 0u && bus.read8(p2_base) != 0u) {
            if (guard_mode_ == DummyGuardMode::AfterFirstHit) {
                const bool p2_in_hitstun =
                    (bus.read8(p2_base + kOffHitstun) != 0u) ||
                    (bus.read16(p2_base + kOffHurtState) == 0x0008u) ||
                    (bus.read16(p2_base + kOffHurtState) == 0x000Cu);
                if (p2_in_hitstun) {
                    state_.guard_armed = 1u;
                }
            }
            const bool should_block =
                (guard_mode_ == DummyGuardMode::Always) ||
                (guard_mode_ == DummyGuardMode::AfterFirstHit && state_.guard_armed != 0u);
            if (should_block) {
                const i16 p1_x = static_cast<i16>(bus.read16(p1_base + kOffPosX));
                const i16 p2_x = static_cast<i16>(bus.read16(p2_base + kOffPosX));
                if (p1_x <= p2_x) {
                    bus.input().p2.right = true; // Hold away (back) when P2 is on the right
                } else {
                    bus.input().p2.left = true;  // Hold away (back) when P2 is on the left
                }
                // Match crouching attacks (lows) automatically when P1 is crouching
                const bool p1_crouching =
                    (bus.read8(p1_base + kOffActionState) == 0x0Cu) || bus.input().p1.down;
                if (p1_crouching) {
                    bus.input().p2.down = true;
                }
            }
        }
    }
}

void TrainingSystem::update_frame_data(const MemoryBus& bus) noexcept {
    if (fd_.display_timer > 0u) --fd_.display_timer;

    const u32 p1_base = kAddrFighterBase[static_cast<std::size_t>(ram::point_slot(0))];
    const u32 p2_base = kAddrFighterBase[static_cast<std::size_t>(ram::point_slot(1))];

    const auto ready = [&bus](u32 fbase) noexcept {
        return can_act(bus, fbase) && !is_fighter_busy(bus, fbase);
    };
    const bool p1_atk = (bus.read8(p1_base + kOffAttackPhase) & 0xC0u) != 0u;
    const bool p1_box = ((bus.read16(p1_base + kOffBoxHitIdx) & 0x03FFu) != 0u) ||
                        (bus.read16(p1_base + kOffAttackBoxIdx) != 0u);
    const bool p2_ready = ready(p2_base);

    // Hitstop freezes both fighters: no startup/active/recovery progress while either is frozen.
    if (bus.read8(p1_base + kOffHitstop) != 0u || bus.read8(p2_base + kOffHitstop) != 0u) {
        fd_prev_p1_atk_ = p1_atk;
        return;
    }

    if (p1_atk && !fd_prev_p1_atk_) {
        fd_cur_startup_ = 0u;
        fd_cur_active_ = 0u;
        fd_saw_active_ = false;
        fd_saw_p2_stun_ = false;
        fd_tracking_ = true;
        fd_tick_ = 0;
        fd_p1_done_ = -1;
        fd_p2_done_ = -1;
    }

    if (p1_atk) {
        if (p1_box) {
            if (!fd_saw_active_) {
                fd_saw_active_ = true;
                fd_.last_startup = static_cast<u16>(fd_cur_startup_ + 1u);
                fd_.has_startup = true;
            }
            ++fd_cur_active_;
            fd_.last_active = fd_cur_active_;
            fd_.display_timer = 180u;
        } else if (!fd_saw_active_) {
            ++fd_cur_startup_;
        }
    }

    if (fd_tracking_) {
        ++fd_tick_;
        if (!p2_ready) fd_saw_p2_stun_ = true;
        if (!p1_atk && ready(p1_base) && fd_p1_done_ < 0) fd_p1_done_ = fd_tick_;
        if (fd_saw_p2_stun_ && p2_ready && fd_p2_done_ < 0) fd_p2_done_ = fd_tick_;

        if (fd_p1_done_ >= 0 && fd_p2_done_ >= 0) {
            fd_.last_advantage = static_cast<i16>(std::clamp<i32>(fd_p2_done_ - fd_p1_done_, -99, 99));
            fd_.has_advantage = true;
            fd_.display_timer = 180u;
            fd_tracking_ = false;
        } else if (fd_tick_ > 240) {
            fd_tracking_ = false;
        }
    }
    fd_prev_p1_atk_ = p1_atk;
}

void TrainingSystem::collect_collision_boxes(const MemoryBus& bus) noexcept {
    box_count_ = 0u;
    const i32 obj_xoffs = static_cast<i32>(bus.ppu().obj_x_offset() & 0x3FFu);
    const i32 obj_yoffs = static_cast<i32>(bus.ppu().obj_y_offset() & 0x3FFu);
    const i32 xoffs = 64 - obj_xoffs;
    const i32 yoffs = 16 - obj_yoffs;

    static constexpr std::array<u32, 6> kAllFighters = {
        0xFF4000u, 0xFF4400u, 0xFF4800u, 0xFF4C00u, 0xFE0000u, 0xFE0400u
    };

    // Camera X/Y from sub_01E800's layer table at 0x01E7EC (0 when the struct has no layer).
    auto camera_for = [&](u32 base, i32& cam_x, i32& cam_y) noexcept {
        const u8 layer = bus.read8(base + kOffCamLayer);
        const u32 cam_base = ram::camera_base_for_layer(layer);
        cam_x = static_cast<i32>(static_cast<i16>(bus.read16(cam_base + ram::kOffCamX)));
        cam_y = static_cast<i32>(static_cast<i16>(bus.read16(cam_base + ram::kOffCamY)));
    };

    auto emit_object_boxes = [&](u32 base, i32 cam_x, i32 cam_y) noexcept {
        const u32 box_tbl = bus.read32(base + kOffBoxGeomTbl);
        if (box_tbl < 0x000080u || box_tbl >= 0x3F0000u) return;

        const i32 pos_x = static_cast<i32>(static_cast<i16>(bus.read16(base + kOffPosX)));
        const i32 pos_y = static_cast<i32>(static_cast<i16>(bus.read16(base + kOffPosY)));
        const u8 flip_byte = bus.read8(base + kOffSpriteFlip);
        const bool facing_right = (flip_byte & 1u) != 0u;
        const bool flip_y = (flip_byte & 2u) != 0u;
        const bool can_hit = bus.read8(base + kOffCanHit) != 0u;
        const bool can_be_hit = bus.read8(base + kOffCanBeHit) != 0u;

        auto emit_box = [&](u32 idx_off, BoxKind kind, bool apply_flip_y, u32 skip_mask) noexcept {
            if (box_count_ >= kMaxCollisionBoxes) return;
            const u32 raw = bus.read16(base + idx_off);
            if ((raw & skip_mask) != 0u) return;      // e.g. bit15 on attack boxes = throw range
            const u32 idx = raw & 0x1FFFu;
            if (idx == 0u) return;
            const u32 entry = box_tbl + (idx << 3u);
            if (entry + 8u > 0x3F0000u) return;

            const i32 cx = static_cast<i32>(static_cast<i16>(bus.read16(entry + 0u)));
            const i32 hw = static_cast<i32>(static_cast<i16>(bus.read16(entry + 2u)));
            const i32 cy = static_cast<i32>(static_cast<i16>(bus.read16(entry + 4u)));
            const i32 hh = static_cast<i32>(static_cast<i16>(bus.read16(entry + 6u)));
            if (hw <= 0 || hh <= 0 || hw > 240 || hh > 200) return;

            const i32 world_cx = facing_right ? (pos_x - cx) : (pos_x + cx);
            const i32 world_cy = pos_y + ((apply_flip_y && flip_y) ? -cy : cy);
            const i32 rx = (world_cx - cam_x) + xoffs;
            const i32 ry = (world_cy - cam_y) + yoffs;
            boxes_[box_count_++] = ScreenBox{
                static_cast<i16>(rx - hw),
                static_cast<i16>(ry - hh),
                static_cast<i16>(rx + hw),
                static_cast<i16>(ry + hh),
                kind
            };
        };

        emit_box(kOffBoxPushIdx,  BoxKind::Push, false, 0u);
        if (can_be_hit) {
            emit_box(kOffBoxHurtHead,  BoxKind::Hurt, true, 0u);
            emit_box(kOffBoxHurtBody,  BoxKind::Hurt, true, 0u);
            emit_box(kOffBoxHurtLegs,  BoxKind::Hurt, true, 0u);
            emit_box(kOffBoxHurtExtra, BoxKind::Hurt, true, 0u);
        }
        if (can_hit) {
            emit_box(kOffBoxHitIdx,  BoxKind::Hit, true, 0x8000u);
            emit_box(kOffBoxHitIdx2, BoxKind::Hit, true, 0x8000u);
        }
    };

    for (u32 fbase : kAllFighters) {
        if (bus.read8(fbase) == 0u) continue;
        i32 cam_x = 0;
        i32 cam_y = 0;
        camera_for(fbase, cam_x, cam_y);
        emit_object_boxes(fbase, cam_x, cam_y);
    }

    // Projectiles and other player-owned objects live in a shared pool enumerated by a
    // per-player pointer registry (confirmed on 961004: 0xFFE3D4 for P1, 0xFFE524 for P2,
    // growing downward, terminated by the player's point struct pointer). Each object uses
    // the same box layout as a fighter. Draw only objects that actually carry boxes.
    static constexpr std::array<u32, 2> kProjRegistry = {0xFFE3D4u, 0xFFE524u};
    static constexpr std::array<u32, 2> kProjSentinel = {0xFF4000u, 0xFF4400u};
    static constexpr std::size_t kProjScanSlots = 16u;
    std::array<u32, 32> seen_objects{};
    std::size_t seen_count = 0u;

    for (std::size_t team = 0; team < kProjRegistry.size(); ++team) {
        i32 cam_x = 0;
        i32 cam_y = 0;
        camera_for(kProjSentinel[team], cam_x, cam_y);
        const u32 start = kProjRegistry[team];
        const u32 sentinel = kProjSentinel[team];
        for (std::size_t i = 0; i < kProjScanSlots; ++i) {
            const u32 obj = bus.read32(start - static_cast<u32>(i) * 4u);
            if (obj == sentinel || obj < 0xFF0000u || obj >= 0x01000000u) break;
            if (obj >= 0xFF4000u && obj < 0xFF5000u) continue; // never draw a fighter twice
            bool dup = false;
            for (std::size_t k = 0; k < seen_count; ++k) {
                if (seen_objects[k] == obj) { dup = true; break; }
            }
            if (dup) continue;
            if (seen_count < seen_objects.size()) seen_objects[seen_count++] = obj;
            emit_object_boxes(obj, cam_x, cam_y);
        }
    }
}

void TrainingSystem::record_input_history(const PlayerInput& p1) noexcept {
    u8 dir = 0u;
    if (p1.right) dir |= 1u;
    if (p1.left)  dir |= 2u;
    if (p1.down)  dir |= 4u;
    if (p1.up)    dir |= 8u;
    u8 btn = 0u;
    if (p1.lp)      btn |= 1u << 0;
    if (p1.mp)      btn |= 1u << 1;
    if (p1.hp)      btn |= 1u << 2;
    if (p1.lk)      btn |= 1u << 3;
    if (p1.mk)      btn |= 1u << 4;
    if (p1.hk)      btn |= 1u << 5;
    if (p1.assist1) btn |= 1u << 6;
    if (p1.assist2) btn |= 1u << 7;

    if (history_count_ > 0u && history_[0].dir_mask == dir && history_[0].btn_mask == btn) {
        if (history_[0].frames < 99u) ++history_[0].frames;
        return;
    }
    // Shift newest entry to index 0 (ignore purely neutral repeats after neutral)
    const std::size_t keep = std::min(history_count_, kInputHistoryMax - 1u);
    for (std::size_t i = keep; i > 0u; --i) {
        history_[i] = history_[i - 1u];
    }
    history_[0] = InputHistoryEntry{dir, btn, 1u};
    history_count_ = keep + 1u;
}

void TrainingSystem::pre_frame(MemoryBus& bus) noexcept {
    if (mode_ == TrainingMode::Off) {
        state_.in_battle = 0u;
        return;
    }

    const u16 game_mode      = bus.read16(kAddrGameMode);
    const u8  round_state    = bus.read8(kAddrRoundState);
    const u8  in_game        = bus.read8(kAddrInGame);
    const u8  active_players = bus.read8(kAddrActivePlayers);
    const bool fighters_live = (bus.read8(kAddrFighterBase[0]) != 0u && bus.read8(kAddrFighterBase[1]) != 0u);
    if (game_mode != 0x0008u || round_state != 0x08u || in_game != 1u || active_players == 0u || !fighters_live) {
        state_.in_battle = 0u;
        state_.idle_frames = {0u, 0u};
        state_.idle_frames_partner = {0u, 0u};
        state_.p2_combo_dmg = 0u;
        state_.p2_last_combo_dmg = 0u;
        state_.p2_last_hit_dmg = 0u;
        state_.dmg_display_timer = 0u;
        state_.guard_armed = 0u;
        state_.arena_captured = 0u;
        return;
    }

    state_.in_battle = 1u;
    // Capture natural stage center & ground Y once at battle start for Quick Position Reset
    if (state_.arena_captured == 0u) {
        const u32 p1b = kAddrFighterBase[static_cast<std::size_t>(ram::point_slot(0))];
        const u32 p2b = kAddrFighterBase[static_cast<std::size_t>(ram::point_slot(1))];
        const i16 x1 = static_cast<i16>(bus.read16(p1b + kOffPosX));
        const i16 x2 = static_cast<i16>(bus.read16(p2b + kOffPosX));
        const i16 y1 = static_cast<i16>(bus.read16(p1b + kOffPosY));
        if (x1 != 0 || x2 != 0) {
            state_.arena_center_x = static_cast<i16>((static_cast<i32>(x1) + static_cast<i32>(x2)) / 2);
            state_.arena_ground_y = y1;
            state_.arena_captured = 1u;
        }
    }
    if (!dummy_applied_this_frame_) {
        apply_dummy_pre(bus);
    }
    dummy_applied_this_frame_ = false;
    if (show_input_history_ && dummy_state_ != DummyState::Recording) {
        record_input_history(bus.input().p1);
    }

    // 1. Infinite Round Timer (99s, verified at 00A4AC/00A4B2)
    bus.write8(kAddrTimerBcd, 0x99u);
    bus.write8(kAddrTimerSub, 0x28u);

    // 2. Enforce anti-KO HP safety floor for protected teams & snapshot pre-step HP
    for (int team = 0; team < 2; ++team) {
        const std::size_t ti = static_cast<std::size_t>(team);
        const bool protected_team = (team == 1) || (mode_ == TrainingMode::Full);
        const int active_slot = ram::point_slot(team);
        const int partner_slot = ram::partner_slot(team);
        const u32 active_base = kAddrFighterBase[static_cast<std::size_t>(active_slot)];
        const u32 partner_base = kAddrFighterBase[static_cast<std::size_t>(partner_slot)];
        const bool assist_live = (teams_ != nullptr) && teams_->assist_on_screen(team);

        if (!protected_team) {
            state_.pre_hp[ti] = bus.read16(active_base + kOffFighterHp);
            state_.pre_partner_hp[ti] = bus.read16(partner_base + kOffFighterHp);
            continue;
        }

        if (assist_live) {
            // The Partner slot is an on-screen teammate taking real hits: only apply the floor,
            // so Assist damage stays visible and is tracked by post_frame().
            u16 php = bus.read16(partner_base + kOffFighterHp);
            if (php < kSafetyFloorHp || php > kMaxHp) {
                set_fighter_full_hp(bus, partner_slot, team, false);
                php = kMaxHp;
            }
            state_.pre_partner_hp[ti] = php;
        } else {
            // Keep the tagged-out partner topped up so tag-ins are always 100% healthy
            set_fighter_full_hp(bus, partner_slot, team, false);
            state_.pre_partner_hp[ti] = kMaxHp;
        }

        // 3v3: the two off-screen reserves live only in the TeamMember bank -> refill them too.
        if (teams_ != nullptr) {
            (void)teams_->refill_bench_hp(team);
        }

        // Safety floor before frame step: guarantees no single hit/Super can ever trigger KO!
        u16 hp = bus.read16(active_base + kOffFighterHp);
        if (hp < kSafetyFloorHp || hp > kMaxHp) {
            set_fighter_full_hp(bus, active_slot, team, true);
            hp = kMaxHp;
        }
        state_.pre_hp[ti] = hp;
    }
}

void TrainingSystem::post_frame(MemoryBus& bus) noexcept {
    if (mode_ == TrainingMode::Off || state_.in_battle == 0u) return;

    const u16 game_mode      = bus.read16(kAddrGameMode);
    const u8  round_state    = bus.read8(kAddrRoundState);
    const u8  in_game        = bus.read8(kAddrInGame);
    const u8  active_players = bus.read8(kAddrActivePlayers);
    const bool fighters_live = (bus.read8(kAddrFighterBase[0]) != 0u && bus.read8(kAddrFighterBase[1]) != 0u);
    if (game_mode != 0x0008u || round_state != 0x08u || in_game != 1u || active_players == 0u || !fighters_live) {
        state_.in_battle = 0u;
        return;
    }

    // Keep Round Timer frozen post-step as well
    bus.write8(kAddrTimerBcd, 0x99u);
    bus.write8(kAddrTimerSub, 0x28u);

    if (state_.dmg_display_timer > 0u) {
        --state_.dmg_display_timer;
    }
    if (state_.reset_toast_timer > 0u) {
        --state_.reset_toast_timer;
    }
    if (slot_toast_timer_ > 0u) {
        --slot_toast_timer_;
    }

    for (int team = 0; team < 2; ++team) {
        const std::size_t ti = static_cast<std::size_t>(team);
        const bool protected_team = (team == 1) || (mode_ == TrainingMode::Full);
        if (!protected_team) continue;

        const int active_slot = ram::point_slot(team);
        const int partner_slot = ram::partner_slot(team);
        const u32 fbase = kAddrFighterBase[static_cast<std::size_t>(active_slot)];
        const u32 pbase = kAddrFighterBase[static_cast<std::size_t>(partner_slot)];
        const bool assist_live = (teams_ != nullptr) && teams_->assist_on_screen(team);

        u16 cur_hp = bus.read16(fbase + kOffFighterHp);
        u16 dmg_point = 0u;
        if (state_.pre_hp[ti] <= kMaxHp && cur_hp < state_.pre_hp[ti]) {
            const u16 dmg = static_cast<u16>(state_.pre_hp[ti] - cur_hp);
            if (dmg <= 90u) dmg_point = dmg;
        }

        // On-screen MvC2 Assist (Happy Birthday!) counts as a live teammate for damage tracking.
        u16 partner_hp = bus.read16(pbase + kOffFighterHp);
        u16 dmg_assist = 0u;
        bool partner_took_damage = false;
        if (assist_live) {
            if (state_.pre_partner_hp[ti] <= kMaxHp && partner_hp < state_.pre_partner_hp[ti]) {
                const u16 dmg = static_cast<u16>(state_.pre_partner_hp[ti] - partner_hp);
                if (dmg <= 90u) {
                    dmg_assist = dmg;
                    partner_took_damage = true;
                }
            }
        }

        if (team == 1) {
            const u16 total = static_cast<u16>(dmg_point + dmg_assist);
            if (total > 0u) {
                state_.p2_combo_dmg = static_cast<u16>(std::min<u32>(999u, state_.p2_combo_dmg + total));
                state_.p2_last_hit_dmg = total;
                state_.dmg_display_timer = 150u;
            }
        }

        // Absolute KO guard: never allow HP to sit at 0 after any hit!
        if (cur_hp == 0u || cur_hp > kMaxHp) {
            set_fighter_full_hp(bus, active_slot, team, true);
            cur_hp = kMaxHp;
        }
        if (assist_live && (partner_hp == 0u || partner_hp > kMaxHp)) {
            set_fighter_full_hp(bus, partner_slot, team, false);
            partner_hp = kMaxHp;
        }

        if (dmg_point > 0u || is_fighter_busy(bus, fbase)) {
            state_.idle_frames[ti] = 0u;
        } else {
            if (state_.idle_frames[ti] < 0xFFFFu) {
                ++state_.idle_frames[ti];
            }
            if (state_.idle_frames[ti] >= kRegenDelayFrames) {
                if (team == 1) {
                    if (state_.p2_combo_dmg > 0u) {
                        state_.p2_last_combo_dmg = state_.p2_combo_dmg;
                        state_.p2_combo_dmg = 0u;
                    }
                    state_.guard_armed = 0u; // Disarm AfterFirstHit guard once combo ends!
                }
                if (cur_hp < kMaxHp) {
                    const u16 next_hp = static_cast<u16>(std::min<u32>(kMaxHp, static_cast<u32>(cur_hp) + kRegenRatePerFrame));
                    bus.write16(fbase + kOffFighterHp, next_hp);
                    bus.write16(kAddrTeamActiveHp[ti], next_hp);
                }
                const u16 cur_red = bus.read16(fbase + kOffFighterRedHp);
                if (cur_red < kMaxHp) {
                    const u16 next_red = static_cast<u16>(std::min<u32>(kMaxHp, static_cast<u32>(cur_red) + kRegenRatePerFrame));
                    bus.write16(fbase + kOffFighterRedHp, next_red);
                }
            }
        }

        // Assist slot smooth regeneration (no HUD mirror: it is not the Point life bar).
        if (assist_live) {
            if (partner_took_damage || is_fighter_busy(bus, pbase)) {
                state_.idle_frames_partner[ti] = 0u;
            } else {
                if (state_.idle_frames_partner[ti] < 0xFFFFu) {
                    ++state_.idle_frames_partner[ti];
                }
                if (state_.idle_frames_partner[ti] >= kRegenDelayFrames) {
                    if (partner_hp < kMaxHp) {
                        const u16 next_hp = static_cast<u16>(std::min<u32>(kMaxHp, static_cast<u32>(partner_hp) + kRegenRatePerFrame));
                        bus.write16(pbase + kOffFighterHp, next_hp);
                    }
                    const u16 cur_red = bus.read16(pbase + kOffFighterRedHp);
                    if (cur_red < kMaxHp) {
                        const u16 next_red = static_cast<u16>(std::min<u32>(kMaxHp, static_cast<u32>(cur_red) + kRegenRatePerFrame));
                        bus.write16(pbase + kOffFighterRedHp, next_red);
                    }
                }
            }
        }
    }

    // In Full Training Mode, keep both teams' Super Combo gauge topped up at LV 3!
    if (mode_ == TrainingMode::Full) {
        for (int team = 0; team < 2; ++team) {
            const u32 team_base = kAddrFighterBase[static_cast<std::size_t>(team)];
            bus.write8(team_base + kOffSuperLevel, kMaxSuperStock);
            bus.write16(team_base + kOffSuperGauge, 0u);
        }
    }

    if (show_frame_data_) {
        update_frame_data(bus);
    }
    if (show_hitboxes_) {
        collect_collision_boxes(bus);
    } else {
        box_count_ = 0u;
    }
}

bool TrainingSystem::needs_overlay() const noexcept {
    return mode_ != TrainingMode::Off && state_.in_battle != 0u;
}

void TrainingSystem::render_overlay_rgba(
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

    // 0. ROM-verified Hitbox / Hurtbox / Pushbox Viewer (drawn underneath HUD text)
    if (show_hitboxes_ && box_count_ > 0u) {
        const int origin_x = 256 - (canvas_w / 2);
        const int origin_y = 16;
        auto draw_kind = [&](BoxKind target, Col4 fill_c, Col4 brd_c) noexcept {
            for (std::size_t i = 0; i < box_count_; ++i) {
                const auto& b = boxes_[i];
                if (b.kind != target) continue;
                const int sx0 = static_cast<int>(b.x0) - origin_x;
                const int sy0 = static_cast<int>(b.y0) - origin_y;
                const int bw  = static_cast<int>(b.x1 - b.x0);
                const int bh  = static_cast<int>(b.y1 - b.y0);
                if (bw <= 0 || bh <= 0) continue;
                fill_rect(out_rgba, canvas_w, canvas_h, sx0, sy0, bw, bh, fill_c);
                stroke_rect(out_rgba, canvas_w, canvas_h, sx0, sy0, bw, bh, brd_c);
            }
        };
        draw_kind(BoxKind::Push, Col4{64, 156, 255, 48},  Col4{96, 196, 255, 220});
        draw_kind(BoxKind::Hurt, Col4{48, 224, 96, 46},   Col4{96, 255, 136, 215});
        draw_kind(BoxKind::Hit,  Col4{255, 48, 48, 76},   Col4{255, 96, 96, 240});
    }

    // 1. P1 Input History floating vertical strip on the left (below native "XX HITS!" counter,
    //    no dark backdrop box so gameplay and combo hit counter stay 100% unobstructed)
    if (show_input_history_ && history_count_ > 0u) {
        const int ox = (canvas_w - kCps2NativeWidth) / 2;
        const int hx = std::max(2, ox + 4);
        const int hy = 88;
        const int row_h = 9;

        static constexpr std::array<Col4, 8> kBtnCols = {{
            Col4{96, 184, 255, 255},  // LP
            Col4{255, 224, 72, 255},  // MP
            Col4{255, 86, 86, 255},   // HP
            Col4{88, 240, 228, 255},  // LK
            Col4{104, 236, 120, 255}, // MK
            Col4{255, 148, 64, 255},  // HK
            Col4{208, 128, 255, 255}, // A1
            Col4{255, 120, 210, 255}, // A2
        }};
        static constexpr std::array<const char*, 8> kBtnLbl = {
            "LP", "MP", "HP", "LK", "MK", "HK", "A1", "A2"
        };

        for (std::size_t i = 0; i < history_count_; ++i) {
            const auto& e = history_[i];
            const int ry = hy + static_cast<int>(i) * row_h;
            char fbuf[8]{};
            std::snprintf(fbuf, sizeof(fbuf), "%02u", static_cast<unsigned>(std::min<u16>(e.frames, 99u)));
            draw_str5(out_rgba, canvas_w, canvas_h, hx, ry, fbuf, Col4{204, 224, 248, 245});
            draw_dir_icon(out_rgba, canvas_w, canvas_h, hx + 14, ry, e.dir_mask);
            int bx = hx + 23;
            for (int b = 0; b < 8; ++b) {
                if ((e.btn_mask & static_cast<u8>(1u << b)) == 0u) continue;
                if (bx + 13 > hx + 84) break;
                const std::size_t bi = static_cast<std::size_t>(b);
                fill_rect(out_rgba, canvas_w, canvas_h, bx, ry, 13, 7, Col4{14, 20, 36, 210});
                draw_str5(out_rgba, canvas_w, canvas_h, bx + 1, ry, kBtnLbl[bi], kBtnCols[bi]);
                bx += 14;
            }
        }
    }

    // 1b. P2 Dummy Multi-Slot Record / Playback / Loop top-center indicator badge
    if (dummy_state_ != DummyState::Idle) {
        char dbuf[40]{};
        const std::size_t active_len = dummy_lens_[dummy_playing_slot_];
        const unsigned cur_tenths = static_cast<unsigned>(
            ((dummy_state_ == DummyState::Recording ? active_len : dummy_pos_) * 10u) / 60u);
        const unsigned tot_tenths = static_cast<unsigned>((active_len * 10u) / 60u);
        const unsigned snum = static_cast<unsigned>(dummy_playing_slot_) + 1u;
        if (dummy_state_ == DummyState::Recording) {
            std::snprintf(dbuf, sizeof(dbuf), "REC S%u %u.%uS", snum, cur_tenths / 10u, cur_tenths % 10u);
        } else if (dummy_slot_mode_ == DummySlotMode::Random) {
            std::snprintf(dbuf, sizeof(dbuf), "RND S%u %u.%u/%u.%uS",
                          snum, cur_tenths / 10u, cur_tenths % 10u, tot_tenths / 10u, tot_tenths % 10u);
        } else if (dummy_state_ == DummyState::Looping) {
            std::snprintf(dbuf, sizeof(dbuf), "LOOP S%u %u.%u/%u.%uS",
                          snum, cur_tenths / 10u, cur_tenths % 10u, tot_tenths / 10u, tot_tenths % 10u);
        } else {
            std::snprintf(dbuf, sizeof(dbuf), "PLAY S%u %u.%u/%u.%uS",
                          snum, cur_tenths / 10u, cur_tenths % 10u, tot_tenths / 10u, tot_tenths % 10u);
        }
        const std::string dtxt(dbuf);
        const int dw = static_cast<int>(dtxt.size()) * 6 + 10;
        const int dx = (canvas_w - dw) / 2;
        const int dy = 48;
        const Col4 dcol = (dummy_state_ == DummyState::Recording)
            ? Col4{255, 84, 84, 255}
            : Col4{96, 232, 255, 255};
        fill_rect(out_rgba, canvas_w, canvas_h, dx, dy, dw, 11, Col4{18, 12, 24, 215});
        stroke_rect(out_rgba, canvas_w, canvas_h, dx, dy, dw, 11, dcol);
        draw_str5(out_rgba, canvas_w, canvas_h, dx + 5, dy + 2, dtxt, dcol);
    } else if (slot_toast_timer_ > 0u) {
        const char* stxt = (dummy_slot_mode_ == DummySlotMode::Random) ? "DUMMY: RANDOM"
                         : (dummy_slot_mode_ == DummySlotMode::Slot2)  ? "DUMMY: SLOT 2"
                         : (dummy_slot_mode_ == DummySlotMode::Slot3)  ? "DUMMY: SLOT 3"
                                                                       : "DUMMY: SLOT 1";
        const int dw = static_cast<int>(std::string_view(stxt).size()) * 6 + 10;
        const int dx = (canvas_w - dw) / 2;
        const int dy = 48;
        fill_rect(out_rgba, canvas_w, canvas_h, dx, dy, dw, 11, Col4{12, 22, 42, 215});
        stroke_rect(out_rgba, canvas_w, canvas_h, dx, dy, dw, 11, Col4{255, 224, 96, 255});
        draw_str5(out_rgba, canvas_w, canvas_h, dx + 5, dy + 2, stxt, Col4{255, 232, 120, 255});
    } else if (guard_mode_ != DummyGuardMode::Off) {
        const char* gtxt = (guard_mode_ == DummyGuardMode::Always) ? "GUARD: ALWAYS"
                         : (state_.guard_armed != 0u ? "GUARD: BLOCK!" : "GUARD: 1ST HIT");
        const Col4 gcol = (state_.guard_armed != 0u || guard_mode_ == DummyGuardMode::Always)
            ? Col4{110, 240, 255, 255}
            : Col4{200, 220, 245, 230};
        const int gw = static_cast<int>(std::string_view(gtxt).size()) * 6 + 8;
        const int gx = canvas_w - gw - 6;
        const int gy = canvas_h - 14;
        fill_rect(out_rgba, canvas_w, canvas_h, gx, gy, gw, 11, Col4{10, 18, 36, 195});
        stroke_rect(out_rgba, canvas_w, canvas_h, gx, gy, gw, 11, gcol);
        draw_str5(out_rgba, canvas_w, canvas_h, gx + 4, gy + 2, gtxt, gcol);
    }

    // 1c. Quick Position Reset callout (Spec 022 Arcade Typography)
    if (state_.reset_toast_timer > 0u && state_.reset_toast_kind >= 1u && state_.reset_toast_kind <= 3u) {
        const char* rtxt = (state_.reset_toast_kind == 2u) ? "RESET: LEFT"
                         : (state_.reset_toast_kind == 3u) ? "RESET: RIGHT"
                                                           : "RESET: CENTER";
        const int tw = measure_xmvsf_arcade_text_w(rtxt, 1);
        const int tx = (canvas_w - tw) / 2;
        draw_xmvsf_arcade_text(out_rgba, canvas_w, canvas_h, tx, 64, rtxt,
                               ArcadeTextPalette::ElectricCyan, 1, -1, 255u);
    }

    // 2. Live Frame Data bar right above the bottom-center Training badge
    if (show_frame_data_ && fd_.display_timer > 0u && (fd_.has_startup || fd_.has_advantage)) {
        char fdbuf[48]{};
        if (fd_.has_advantage) {
            std::snprintf(fdbuf, sizeof(fdbuf), "ST:%02u ACT:%02u ADV:%+dF",
                          static_cast<unsigned>(fd_.last_startup),
                          static_cast<unsigned>(fd_.last_active),
                          static_cast<int>(fd_.last_advantage));
        } else {
            std::snprintf(fdbuf, sizeof(fdbuf), "ST:%02u ACT:%02u",
                          static_cast<unsigned>(fd_.last_startup),
                          static_cast<unsigned>(fd_.last_active));
        }
        const std::string ftxt(fdbuf);
        const int fw = static_cast<int>(ftxt.size()) * 6 + 10;
        const int fx = (canvas_w - fw) / 2;
        const int fy = canvas_h - 27;
        const Col4 adv_col = !fd_.has_advantage ? Col4{164, 224, 255, 255}
                           : (fd_.last_advantage > 0 ? Col4{104, 255, 136, 255}
                           : (fd_.last_advantage < 0 ? Col4{255, 108, 108, 255}
                                                     : Col4{255, 232, 96, 255}));
        fill_rect(out_rgba, canvas_w, canvas_h, fx, fy, fw, 11, Col4{8, 18, 36, 208});
        stroke_rect(out_rgba, canvas_w, canvas_h, fx, fy, fw, 11, adv_col);
        draw_str5(out_rgba, canvas_w, canvas_h, fx + 5, fy + 2, ftxt, adv_col);
    }

    // 3. Bottom-center Training Mode / Live Damage callout in official Spec 022 XMVSF Arcade Typography
    const u16 shown_dmg = (state_.p2_combo_dmg > 0u) ? state_.p2_combo_dmg : state_.p2_last_combo_dmg;
    const int by = canvas_h - 13;
    if (state_.dmg_display_timer > 0u && shown_dmg > 0u) {
        char label[40]{};
        std::snprintf(label, sizeof(label), "DMG:%u HIT:%u",
                      static_cast<unsigned>(shown_dmg),
                      static_cast<unsigned>(state_.p2_last_hit_dmg));
        const int tw = measure_xmvsf_arcade_text_w(label, 1);
        const int tx = (canvas_w - tw) / 2;
        draw_xmvsf_arcade_text(out_rgba, canvas_w, canvas_h, tx, by, label,
                               ArcadeTextPalette::GoldFire, 1, -1, 255u);
    } else if (mode_ == TrainingMode::Full) {
        static constexpr const char* kPart1 = "TRAIN:";
        static constexpr const char* kPart2 = "FULL";
        const int w1 = measure_xmvsf_arcade_text_w(kPart1, 1);
        const int w2 = measure_xmvsf_arcade_text_w(kPart2, 1);
        const int total_w = w1 + 2 + w2;
        const int tx = (canvas_w - total_w) / 2;
        draw_xmvsf_arcade_text(out_rgba, canvas_w, canvas_h, tx, by, kPart1,
                               ArcadeTextPalette::ElectricCyan, 1, -1, 255u);
        draw_xmvsf_arcade_text(out_rgba, canvas_w, canvas_h, tx + w1 + 2, by, kPart2,
                               ArcadeTextPalette::GoldFire, 1, -1, 255u);
    } else {
        static constexpr const char* kLabel = "TRAINING";
        const int tw = measure_xmvsf_arcade_text_w(kLabel, 1);
        const int tx = (canvas_w - tw) / 2;
        draw_xmvsf_arcade_text(out_rgba, canvas_w, canvas_h, tx, by, kLabel,
                               ArcadeTextPalette::ElectricCyan, 1, -1, 255u);
    }
}

} // namespace xmvsf::hal
