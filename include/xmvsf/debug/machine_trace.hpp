#pragma once

#include "xmvsf/core/types.hpp"

#include <array>
#include <atomic>
#include <cstddef>
#include <fstream>
#include <mutex>
#include <string>

namespace xmvsf::debug {

// ---------------------------------------------------------------------------
// Deterministic, read-only machine trace. No record ever mutates simulation state.
// ---------------------------------------------------------------------------
enum class TraceKind : u8 {
    None    = 0u,
    Frame   = 1u,
    Input   = 2u,
    Dispatch = 3u,
    Fighter = 4u,
    Team    = 5u,
    Hook    = 6u,
    Sprite  = 7u,
    Damage  = 8u,
    Stall   = 9u,
};

inline constexpr u32 kFilterFrame   = 1u << 0;
inline constexpr u32 kFilterInput   = 1u << 1;
inline constexpr u32 kFilterDispatch = 1u << 2;
inline constexpr u32 kFilterFighter = 1u << 3;
inline constexpr u32 kFilterTeam    = 1u << 4;
inline constexpr u32 kFilterHook    = 1u << 5;
inline constexpr u32 kFilterSprite  = 1u << 6;
inline constexpr u32 kFilterDamage  = 1u << 7;
inline constexpr u32 kFilterStall   = 1u << 8;
inline constexpr u32 kFilterAll     = 0x1FFu;

/// Fixed-size POD record (72 bytes). Payload layouts by kind:
///  Frame   : v0=P1 bits, v1=P2 bits, v2=CRC32, v3=cycles, v4=native calls, v5=fallback calls,
///            v6=(game_mode<<8)|round_state, v7=team mode
///  Input   : v0=raw P1, v1=effective P1, v2=raw P2, v3=effective P2
///  Dispatch: v0=PC, v1=cycles spent, v2=packed d0..d3 (u16 each), v3=packed d4..d7,
///            v4=packed a0..a3, v5=packed a4..a7, v6=SR, v7=1 if interpreter fallback
///  Fighter : see FighterSnapshot / make_fighter_record()
///  Team    : see TeamSnapshot / make_team_record()
///  Hook    : v0=is_draw, v1=mask, v2=slot base, v3=dispatched address,
///            v4=cycles before, v5=cycles spent, v6=yield flag, v7=slot active
///  Sprite  : v0=slot, v1=anim pointer ($8C), v2=frame index ($85), v3=sort key ($44),
///            v4=queue pointer, v5=OBJ count, v6=CRAM pointer ($228), v7=palette ($48/$4A)
///  Damage  : v0=team, v1=target slot, v2=raw delta, v3=refund, v4=final HP,
///            v5=hitstun, v6=hit count, v7=reserved
///  Stall   : v0=PC, v1=cycles spent, v2..v7=last 6 dispatch PCs
struct TraceRecord {
    u8 kind = static_cast<u8>(TraceKind::None);
    u8 flags = 0u;
    u16 pad = 0u;
    u64 frame = 0u;
    std::array<u64, 8> v{};
};

struct FighterSnapshot {
    u32 slot = 0u;
    u16 char_id = 0u;
    u8 active = 0u;
    u8 visible = 0u;
    u8 sub_lo = 0u;
    u8 sub_hi = 0u;
    u8 action = 0u;
    u8 prev_action = 0u;
    u8 special_id = 0u;  // $D6
    u8 special_flag = 0u; // $259
    u8 invuln = 0u;
    u8 air = 0u;
    u8 facing = 0u;
    u8 hitstun = 0u;
    u8 slot_role = 0u;
    u8 team_220 = 0u;
    u8 pal48 = 0u;
    u8 pal4a = 0u;
    i16 pos_x = 0;
    i16 pos_y = 0;
    u16 hp = 0u;
    u16 red_hp = 0u;
    u16 phase8 = 0u;
    u16 sort44 = 0u;
    u32 anim_ptr = 0u;
    u32 hitbox_ptr = 0u;
    u32 cram_ptr = 0u;
};

struct TeamSnapshot {
    u8 team = 0u;
    u8 active = 0u;
    u8 flash = 0u;
    u8 participants = 0u;
    u8 p2_active = 0u;
    u8 hit_count = 0u;
    u8 prev_chord = 0u;
    u8 exit_timer = 0u;
    u8 point_index = 0u;
    u8 assist_index = 0xFFu;
    u8 slot0 = 0u;
    u8 slot1 = 0u;
    std::array<u8, 3> roles{};
    std::array<u16, 3> hp{};
    std::array<u16, 3> char_ids{};
    u16 prev_opp_hp = 0u;
    u8 mask = 0u;
};

[[nodiscard]] inline TraceRecord make_record(TraceKind kind, u64 frame,
                                              const std::array<u64, 8>& vals,
                                              u8 flags = 0u) noexcept {
    TraceRecord r{};
    r.kind = static_cast<u8>(kind);
    r.flags = flags;
    r.frame = frame;
    r.v = vals;
    return r;
}

[[nodiscard]] inline std::array<u64, 8> pack_dispatch(
    u32 pc, const std::array<u32, 8>& d, const std::array<u32, 8>& a,
    u16 sr, u64 spent, bool fallback) noexcept {
    std::array<u64, 8> v{};
    v[0] = pc;
    v[1] = spent;
    v[2] = static_cast<u64>(d[0] & 0xFFFFu) | (static_cast<u64>(d[1] & 0xFFFFu) << 16u) |
           (static_cast<u64>(d[2] & 0xFFFFu) << 32u) | (static_cast<u64>(d[3] & 0xFFFFu) << 48u);
    v[3] = static_cast<u64>(d[4] & 0xFFFFu) | (static_cast<u64>(d[5] & 0xFFFFu) << 16u) |
           (static_cast<u64>(d[6] & 0xFFFFu) << 32u) | (static_cast<u64>(d[7] & 0xFFFFu) << 48u);
    v[4] = static_cast<u64>(a[0] & 0xFFFFu) | (static_cast<u64>(a[1] & 0xFFFFu) << 16u) |
           (static_cast<u64>(a[2] & 0xFFFFu) << 32u) | (static_cast<u64>(a[3] & 0xFFFFu) << 48u);
    v[5] = static_cast<u64>(a[4] & 0xFFFFu) | (static_cast<u64>(a[5] & 0xFFFFu) << 16u) |
           (static_cast<u64>(a[6] & 0xFFFFu) << 32u) | (static_cast<u64>(a[7] & 0xFFFFu) << 48u);
    v[6] = sr;
    v[7] = fallback ? 1u : 0u;
    return v;
}

[[nodiscard]] inline TraceRecord make_fighter_record(u64 frame, const FighterSnapshot& f) noexcept {
    std::array<u64, 8> v{};
    v[0] = f.slot;
    v[1] = static_cast<u64>(f.active) | (static_cast<u64>(f.visible) << 8u) |
           (static_cast<u64>(f.action) << 16u) | (static_cast<u64>(f.prev_action) << 24u) |
           (static_cast<u64>(f.special_id) << 32u) | (static_cast<u64>(f.special_flag) << 40u) |
           (static_cast<u64>(f.invuln) << 48u) | (static_cast<u64>(f.air) << 56u);
    v[2] = static_cast<u64>(f.char_id) | (static_cast<u64>(f.hp) << 16u) |
           (static_cast<u64>(f.red_hp) << 32u) | (static_cast<u64>(f.facing) << 48u) |
           (static_cast<u64>(f.hitstun) << 56u);
    v[3] = static_cast<u64>(static_cast<u16>(f.pos_x)) |
           (static_cast<u64>(static_cast<u16>(f.pos_y)) << 16u) |
           (static_cast<u64>(f.phase8) << 32u) | (static_cast<u64>(f.sort44) << 48u);
    v[4] = f.anim_ptr;
    v[5] = f.hitbox_ptr;
    v[6] = f.cram_ptr;
    v[7] = static_cast<u64>(f.pal48) | (static_cast<u64>(f.pal4a) << 8u) |
           (static_cast<u64>(f.slot_role) << 16u) | (static_cast<u64>(f.team_220) << 24u) |
           (static_cast<u64>(f.sub_lo) << 32u) | (static_cast<u64>(f.sub_hi) << 48u);
    return make_record(TraceKind::Fighter, frame, v);
}

[[nodiscard]] inline TraceRecord make_team_record(u64 frame, const TeamSnapshot& t) noexcept {
    std::array<u64, 8> v{};
    v[0] = t.team;
    v[1] = static_cast<u64>(t.active) | (static_cast<u64>(t.flash) << 8u) |
           (static_cast<u64>(t.participants) << 16u) | (static_cast<u64>(t.p2_active) << 24u) |
           (static_cast<u64>(t.hit_count) << 32u) | (static_cast<u64>(t.prev_chord) << 40u) |
           (static_cast<u64>(t.exit_timer) << 48u);
    v[2] = static_cast<u64>(t.point_index) | (static_cast<u64>(t.assist_index) << 8u) |
           (static_cast<u64>(t.slot0) << 16u) | (static_cast<u64>(t.slot1) << 24u) |
           (static_cast<u64>(t.roles[0]) << 32u) | (static_cast<u64>(t.roles[1]) << 40u) |
           (static_cast<u64>(t.roles[2]) << 48u);
    v[3] = static_cast<u64>(t.hp[0]) | (static_cast<u64>(t.hp[1]) << 16u) |
           (static_cast<u64>(t.hp[2]) << 32u) | (static_cast<u64>(t.prev_opp_hp) << 48u);
    v[4] = static_cast<u64>(t.char_ids[0]) | (static_cast<u64>(t.char_ids[1]) << 16u) |
           (static_cast<u64>(t.char_ids[2]) << 32u);
    v[5] = t.mask;
    return make_record(TraceKind::Team, frame, v);
}

class MachineTrace {
public:
    static constexpr std::size_t kCapacity = 32768u;

    void configure(u8 level, u32 filter, std::string path, u64 flush_every,
                   u64 frame_lo, u64 frame_hi, u64 watchdog_cycles, bool text) noexcept;
    void shutdown() noexcept;
    void clear() noexcept;
    void set_frame(u64 frame) noexcept { current_frame_ = frame; }
    [[nodiscard]] u64 last_frame() const noexcept { return current_frame_; }

    [[nodiscard]] bool enabled() const noexcept { return enabled_.load(std::memory_order_relaxed); }
    [[nodiscard]] u8 level() const noexcept { return level_; }
    [[nodiscard]] u32 filter() const noexcept { return filter_; }
    [[nodiscard]] u64 watchdog_cycles() const noexcept { return watchdog_cycles_; }
    [[nodiscard]] bool frame_in_window(u64 frame) const noexcept {
        return frame >= frame_lo_ && frame <= frame_hi_;
    }
    [[nodiscard]] std::size_t pending() const noexcept;
    [[nodiscard]] const TraceRecord& at(std::size_t index) const noexcept { return ring_[index]; }

    void write(const TraceRecord& record) noexcept;
    void flush(bool force = false) noexcept;

private:
    std::atomic<bool> enabled_{false};
    u8 level_ = 0u;
    u32 filter_ = kFilterAll;
    u64 flush_every_ = 60u;
    u64 frame_lo_ = 0u;
    u64 frame_hi_ = ~0ull;
    u64 watchdog_cycles_ = 500000u;
    bool text_ = false;
    std::string path_;

    std::array<TraceRecord, kCapacity> ring_{};
    std::atomic<u64> write_{0u};
    u64 flushed_ = 0u;
    u64 current_frame_ = 0u;
    std::mutex file_mutex_;
    std::ofstream file_;
};

[[nodiscard]] MachineTrace& machine_trace() noexcept;

[[nodiscard]] bool trace_wants(TraceKind kind) noexcept;

inline void trace_dispatch(u64 frame, u32 pc, const std::array<u32, 8>& d,
                           const std::array<u32, 8>& a, u16 sr,
                           u64 spent, bool fallback) noexcept {
    if (!trace_wants(TraceKind::Dispatch)) return;
    machine_trace().write(make_record(TraceKind::Dispatch, frame,
                                      pack_dispatch(pc, d, a, sr, spent, fallback)));
}

inline void trace_stall(u64 frame, u32 pc, u64 spent,
                        const std::array<u32, 8>& recent_pcs) noexcept {
    std::array<u64, 8> v{};
    v[0] = pc;
    v[1] = spent;
    for (std::size_t i = 0u; i < 6u; ++i) {
        v[i + 2u] = recent_pcs[i];
    }
    machine_trace().write(make_record(TraceKind::Stall, frame, v));
}

} // namespace xmvsf::debug
