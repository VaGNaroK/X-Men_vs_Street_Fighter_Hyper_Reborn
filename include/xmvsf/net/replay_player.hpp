#pragma once

#include "xmvsf/core/types.hpp"
#include "xmvsf/net/replay.hpp"

#include <array>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace xmvsf::net {

enum class ReplayMode : u8 {
    Inactive = 0,
    Watch,
    TakeoverP1,
    TakeoverP2,
    TasRecord,
};

enum class ReplaySpeed : u8 {
    Quarter = 0, // 0.25x (1 frame every 4 host ticks)
    Half    = 1, // 0.5x  (1 frame every 2 host ticks)
    Normal  = 2, // 1.0x
    Fast2x  = 3, // 2.0x
    Fast4x  = 4, // 4.0x
};

/// Deterministic Replay Player + SF6-style Replay Takeover + BizHawk-style TAS Studio.
class ReplayPlayer {
public:
    static constexpr u32 kKeyframeInterval = 180u; // ~3.0s @ 59.64 Hz
    static constexpr std::size_t kMaxKeyframes = 64u;
    static constexpr std::size_t kTasSlotCount = 4u;

    using LoadStateFn = std::function<bool(const FullMachineState&)>;

    ReplayPlayer() = default;

    /// Loads `data` into the player and starts in `ReplayMode::Watch` at frame 0.
    void start(ReplayData data, const std::filesystem::path& source_path = {});

    /// Starts a fresh empty TAS movie recording from an initial snapshot (or Frame 0 if null).
    void start_fresh_tas(const ReplayHeader& hdr, const FullMachineState* initial_state = nullptr);

    /// Exits replay / takeover / TAS mode cleanly.
    void stop() noexcept;

    [[nodiscard]] bool is_active() const noexcept { return mode_ != ReplayMode::Inactive; }
    [[nodiscard]] ReplayMode mode() const noexcept { return mode_; }
    [[nodiscard]] ReplaySpeed speed() const noexcept { return speed_; }
    [[nodiscard]] bool is_paused() const noexcept { return paused_; }
    [[nodiscard]] u32 current_frame() const noexcept { return cursor_; }
    [[nodiscard]] u32 total_frames() const noexcept { return static_cast<u32>(data_.frames.size()); }
    [[nodiscard]] u32 rerecord_count() const noexcept { return data_.header.rerecord_count; }
    [[nodiscard]] bool show_hud_bar() const noexcept { return show_hud_bar_; }
    [[nodiscard]] bool training_overlay_on() const noexcept { return training_overlay_on_; }
    [[nodiscard]] const ReplayData& data() const noexcept { return data_; }
    [[nodiscard]] const ReplayHeader& header() const noexcept { return data_.header; }

    // --- Playback Controls ---
    void toggle_pause() noexcept { paused_ = !paused_; }
    void set_paused(bool p) noexcept { paused_ = p; }
    void request_frame_step() noexcept { paused_ = true; step_once_ = true; }
    void cycle_speed_faster() noexcept;
    void cycle_speed_slower() noexcept;
    void set_speed(ReplaySpeed s) noexcept { speed_ = s; }
    void toggle_hud_bar() noexcept { show_hud_bar_ = !show_hud_bar_; }
    void toggle_training_overlay() noexcept { training_overlay_on_ = !training_overlay_on_; }

    /// Records a periodic RAM keyframe during playback (called after stepping frame `cursor_`).
    void maybe_capture_keyframe(const FullMachineState& state);

    /// Instant rewind (~3s / nearest prior keyframe) restoring `FullMachineState` via `load_fn`.
    [[nodiscard]] bool rewind(const LoadStateFn& load_fn);

    // --- SF6-Style Replay Takeover ---
    /// Freezes an anchor snapshot at the current frame and hands P1 (`player_idx==0`) or P2 (`1`)
    /// to live local controls while the opponent continues playing exact recorded inputs.
    void begin_takeover(int player_idx, const FullMachineState& current_state);

    /// Restores the takeover anchor snapshot (< 1 ms) so the player can retry the exact setup.
    [[nodiscard]] bool retry_takeover(const LoadStateFn& load_fn);

    /// Exits Takeover and resumes watching from the takeover anchor snapshot.
    [[nodiscard]] bool resume_watch_from_takeover(const LoadStateFn& load_fn);

    // --- BizHawk-Style TAS Mode ---
    /// Truncates the replay at `cursor_`, increments `rerecord_count`, and enters `TasRecord`.
    /// `control_mask`: bit 0 = P1, bit 1 = P2 (default 3 = both).
    void begin_tas_rerecord(u8 control_mask = 3u);

    /// Saves a TAS timeline SaveState into slot `0..3` (stores machine state + input history).
    [[nodiscard]] bool save_tas_slot(std::size_t slot, const FullMachineState& current_state);

    /// Loads TAS timeline SaveState from slot `0..3`, restoring machine + inputs & incrementing `rerecord_count`.
    [[nodiscard]] bool load_tas_slot(std::size_t slot, const LoadStateFn& load_fn);

    /// Exports the current movie (including TAS rerecords) to `dir` as `tas_...xvsrep`.
    [[nodiscard]] bool save_tas_movie(
        const std::filesystem::path& dir,
        u32 final_crc32,
        std::filesystem::path* saved_path_out = nullptr);

    /// Returns how many simulation frames should execute on this host tick (0 when paused/slowmo wait,
    /// 1 at normal/step, 2 or 4 in fast-forward).
    [[nodiscard]] int compute_steps_for_tick() noexcept;

    /// Computes the deterministic `FrameInput` for the next simulation frame and advances `cursor_`.
    /// In `Watch`: returns recorded `frames[cursor_]`.
    /// In `TakeoverP1/P2`: merges live local P1 input with recorded opponent input.
    /// In `TasRecord`: records live input into `frames` at `cursor_`.
    [[nodiscard]] std::optional<FrameInput> next_frame_input(FrameInput live_local_input);

    void set_toast(const std::string& msg, int duration_frames = 120) {
        toast_msg_ = msg;
        toast_timer_ = duration_frames;
    }

    /// Renders compact Replay / Takeover / TAS HUD bar at the bottom of the screen.
    void render_overlay_rgba(
        int canvas_w,
        int canvas_h,
        std::vector<u8>& out_rgba,
        bool clear_canvas = true) const;

private:
    struct Keyframe {
        u32 frame = 0u;
        FullMachineState state{};
    };

    struct TasSlot {
        bool valid = false;
        u32 frame = 0u;
        FullMachineState state{};
        std::vector<FrameInput> frames_prefix;
    };

    ReplayMode mode_ = ReplayMode::Inactive;
    ReplaySpeed speed_ = ReplaySpeed::Normal;
    bool paused_ = false;
    bool step_once_ = false;
    u32 slowmo_tick_ = 0u;
    bool show_hud_bar_ = true;
    bool training_overlay_on_ = false;
    u8 tas_control_mask_ = 3u;

    std::filesystem::path source_path_;
    ReplayData data_{};
    u32 cursor_ = 0u;

    std::vector<Keyframe> keyframes_;
    std::optional<FullMachineState> takeover_anchor_state_;
    u32 takeover_anchor_frame_ = 0u;
    std::array<TasSlot, kTasSlotCount> tas_slots_{};

    mutable std::string toast_msg_;
    mutable int toast_timer_ = 0;
};

} // namespace xmvsf::net
