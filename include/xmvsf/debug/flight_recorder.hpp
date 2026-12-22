#pragma once

#include <array>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <string>

#include "xmvsf/core/types.hpp"

namespace xmvsf::hal {
class MemoryBus;
}

namespace xmvsf::debug {

/// Per-frame custom HAL mechanic event bits passed from the runtime loop.
struct HalFrameEvents {
    u8 parry_mask         = 0u; // bit 0 = P1, bit 1 = P2
    u8 combo_breaker_mask = 0u; // bit 0 = P1, bit 1 = P2
    u8 air_dash_mask      = 0u; // bit 0 = P1, bit 1 = P2
    u8 roll_mask          = 0u; // bit 0 = P1, bit 1 = P2
    u8 team_hyper_mask    = 0u; // bit 0 = P1, bit 1 = P2
    u8 assist_mask        = 0u; // bit 0 = P1, bit 1 = P2
    u8 team_mode_3v3      = 0u; // 0 = 2v2, 1 = 3v3
};

/// Lightweight, 100% read-only Gameplay Flight Recorder (ring-buffered).
///
/// Records human-readable deltas of:
///  - P1/P2 user inputs (directions + buttons + LB/LT macros)
///  - Real-time combat events: Specials, Hypers, Super Freeze, Throws/Grabs,
///    Hitstun/Blockstun, Knockdowns, Tech Hits, Tag-In swaps, KOs, and HAL mechanics
///    (Parry, Air Dash, Roll, Combo Breaker, Assists, Team Hyper)
///  - Frame-time stalls (> 50 ms) and gameplay soft-locks / Super Freeze hangs
///    with full CPS-2 fighter RAM snapshots & M68k PC
///
/// Periodically flushes to `extracted/debug_flight_recorder.log` (and flushes
/// immediately on any stall or freeze) so diagnostics survive force-close / Alt+F4.
/// Strictly read-only: NEVER mutates MemoryBus, M68k, or GGPO Rollback state.
class GameplayFlightRecorder {
public:
    static constexpr std::size_t kMaxRingEntries       = 1500u;
    static constexpr u64         kPeriodicFlushFrames  = 300u;  // ~5s @ 59.64 Hz
    static constexpr double      kStallThresholdMs     = 50.0;  // 3+ dropped frames
    static constexpr u32         kSuperFreezeStuckLim  = 180u;  // ~3s stuck Super Freeze
    static constexpr u32         kSoftlockFramesLim    = 180u;  // ~3s frozen fighter while pressing inputs

    GameplayFlightRecorder() = default;

    /// Enable recording to `output_path` (e.g. `extracted/debug_flight_recorder.log`).
    void configure(const std::filesystem::path& output_path, std::string session_header = "");

    /// Reset internal ring buffer and delta trackers (keeps output path).
    void reset();

    /// Record one frame (100% read-only against `bus`).
    void record_frame(
        u64 frame,
        const hal::MemoryBus& bus,
        u32 m68k_pc,
        double frame_ms,
        const HalFrameEvents& hal_events = {});

    /// Record a custom runtime note (e.g. gamepad hot-plug, pause menu, clean exit).
    void record_note(u64 frame, const char* tag, const std::string& message);

    /// Flush header + ring buffer + latest snapshot to disk immediately.
    void flush();

    [[nodiscard]] bool enabled() const noexcept { return enabled_; }
    [[nodiscard]] u32 stall_count() const noexcept { return stall_count_; }
    [[nodiscard]] u32 freeze_count() const noexcept { return freeze_count_; }
    [[nodiscard]] u64 total_events() const noexcept { return total_events_; }
    [[nodiscard]] const std::deque<std::string>& entries() const noexcept { return ring_; }

private:
    struct FighterTracker {
        u16 char_id     = 0xFFFFu;
        u16 hp          = 0u;
        u16 hurt        = 0u;
        u16 pos_x       = 0u;
        u16 pos_y       = 0u;
        u32 anim_ptr    = 0u;
        u8  action      = 0u;
        u8  air_state   = 0u;
        u8  special_id  = 0u;
        u8  hyper_flag  = 0u;
        u8  tech_flag   = 0u;
        u8  super_lv    = 0u;
        u8  active      = 0u;
        u8  initialized = 0u;
    };

    void push_line(std::string line);
    void snapshot_fighters_to_ring(u64 frame, const hal::MemoryBus& bus, u32 m68k_pc, const char* reason);

    bool enabled_ = false;
    std::filesystem::path output_path_;
    std::string session_header_;
    std::deque<std::string> ring_;

    u64 last_frame_       = 0u;
    u64 last_flush_frame_ = 0u;
    u64 total_events_     = 0u;
    bool dirty_           = false;

    u16 prev_game_mode_    = 0xFFFFu;
    u8  prev_round_state_  = 0xFFu;
    u8  prev_super_freeze_ = 0u;
    u32 super_freeze_run_  = 0u;
    bool super_freeze_reported_ = false;

    std::array<u16, 2> prev_input_mask_{0u, 0u};
    std::array<FighterTracker, 2> prev_fighters_{};
    HalFrameEvents prev_hal_{};

    u32 frozen_fight_frames_ = 0u;
    bool softlock_reported_  = false;
    bool obj_corrupt_reported_ = false;
    u16 prev_timer_val_      = 0xFFFFu;

    u32 stall_count_  = 0u;
    u32 freeze_count_ = 0u;
    std::string last_snapshot_line_;
};

} // namespace xmvsf::debug
