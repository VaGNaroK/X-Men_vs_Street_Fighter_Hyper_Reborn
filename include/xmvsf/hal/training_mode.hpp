#pragma once

#include "xmvsf/core/types.hpp"
#include "xmvsf/hal/memory_bus.hpp"
#include "xmvsf/hal/mvc2_team_system.hpp"

#include <array>
#include <vector>

namespace xmvsf::hal {

/// In-game Training Mode options selectable via Pause Menu / INI config.
enum class TrainingMode : u8 {
    Off        = 0, // Pure Arcade XMVSF (normal timer & KO rules)
    P2Infinite = 1, // Infinite Round Timer (99) + P2 Infinite HP (anti-KO + post-combo regen)
    Full       = 2, // Infinite Round Timer + P1 & P2 Infinite HP + Max LV3 Super Meter
};

/// Training 2.0 (Spec 026): Automatic P2 Dummy Guard behavior.
enum class DummyGuardMode : u8 {
    Off           = 0, // Dummy never blocks automatically
    Always        = 1, // Dummy always blocks incoming attacks
    AfterFirstHit = 2, // Dummy takes 1st hit, then blocks any non-true combo gap until stun ends
};

/// Training 2.0 (Spec 026): Quick 1-button arena position reset presets.
enum class TrainingResetPos : u8 {
    Center      = 0,
    LeftCorner  = 1,
    RightCorner = 2,
};

/// Training 2.0 (Spec 026): Active Dummy recording slot or Random mix-up playback.
enum class DummySlotMode : u8 {
    Slot1  = 0,
    Slot2  = 1,
    Slot3  = 2,
    Random = 3,
};

/// Native C++20 Training Mode Subsystem for XMVSF.
///
/// Verified CPS-2 RAM hooks (`A5 = 0xFF8000`):
/// - `0xFF5008` (`-$2FF8(A5)`): Round timer BCD (locked to `0x99` = 99s)
/// - `0xFF5009` (`-$2FF7(A5)`): Timer sub-second frame counter (locked to `0x28`)
/// - Fighter `$210` (green HP), `$21A` (red cap), `$212/$214` (Super gauge/stock)
///
/// Features:
/// - Anti-KO safety floor before every frame so protected fighters never trigger KO mid-combo
/// - Smooth post-combo regeneration (`+6 HP/frame` after 45 frames out of hitstun) so real
///   normal/special/SecretBoost damage is clearly visible on the life bar & compact HUD
/// - 100% deterministic POD `Snapshot` for SaveState / LoadState / GGPO Rollback.
class TrainingSystem {
public:
    struct Snapshot {
        std::array<u16, 2> pre_hp{0x0090u, 0x0090u};
        std::array<u16, 2> pre_partner_hp{0x0090u, 0x0090u};
        std::array<u16, 2> idle_frames{};
        std::array<u16, 2> idle_frames_partner{};
        u16 p2_combo_dmg = 0;
        u16 p2_last_combo_dmg = 0;
        u16 p2_last_hit_dmg = 0;
        u8  dmg_display_timer = 0;
        u8  in_battle = 0;
        // Spec 026 (Training 2.0) deterministic state
        u8  guard_armed = 0;
        u8  reset_toast_kind = 0; // 0=none, 1=Center, 2=LeftCorner, 3=RightCorner
        u8  reset_toast_timer = 0;
        u8  arena_captured = 0;
        i16 arena_center_x = 0x0200;
        i16 arena_ground_y = 0x0028;
        u32 dummy_rng = 0x2468ACE1u;
    };

    struct InputHistoryEntry {
        u8  dir_mask = 0u; // bit0=R, bit1=L, bit2=D, bit3=U
        u8  btn_mask = 0u; // bit0=LP, 1=MP, 2=HP, 3=LK, 4=MK, 5=HK, 6=A1, 7=A2
        u16 frames   = 0u; // consecutive frames held (displayed 1..99)
    };
    static constexpr std::size_t kInputHistoryMax = 10u;

    struct FrameDataInfo {
        u16 last_startup = 0u;
        u16 last_active  = 0u;
        i16 last_advantage = 0;
        bool has_startup   = false;
        bool has_advantage = false;
        u8 display_timer   = 0u;
    };

    enum class BoxKind : u8 {
        Push = 0,
        Hurt = 1,
        Hit  = 2,
    };
    struct ScreenBox {
        i16 x0 = 0, y0 = 0, x1 = 0, y1 = 0; // In 512x256 CPS-2 raster space (relative to origin_x/y)
        BoxKind kind = BoxKind::Hurt;
    };
    static constexpr std::size_t kMaxCollisionBoxes = 32u;

    enum class DummyState : u8 {
        Idle      = 0,
        Recording = 1,
        Playing   = 2,
        Looping   = 3,
    };
    static constexpr std::size_t kDummyMaxFrames = 600u; // ~10.0s @ 59.64 Hz
    static constexpr std::size_t kDummySlotCount = 3u;   // Slot 1 / 2 / 3 (Spec 026)

    TrainingSystem() = default;

    void reset() noexcept;

    /// Binds the 3v3 Team subsystem so Training Mode also protects the two off-screen reserves
    /// (`CHAR_INACTIVE` bank members) and treats an on-screen MvC2 Assist as a live teammate
    /// (damage tracking + anti-KO + regen) instead of blindly topping it up every frame.
    void bind_team_system(Mvc2TeamSystem* teams) noexcept { teams_ = teams; }
    [[nodiscard]] const Mvc2TeamSystem* team_system() const noexcept { return teams_; }

    void set_mode(TrainingMode mode) noexcept {
        mode_ = mode;
        if (mode_ == TrainingMode::Off) reset();
    }
    [[nodiscard]] TrainingMode mode() const noexcept { return mode_; }
    [[nodiscard]] bool is_enabled() const noexcept { return mode_ != TrainingMode::Off; }

    /// Must be called BEFORE `runner.step_frame()` (after `parry_sys.pre_frame()`).
    /// Locks timer to 99, enforces anti-KO HP safety floor, tops up tagged-out partners,
    /// and snapshots pre-step HP for exact damage measurement.
    void pre_frame(MemoryBus& bus) noexcept;

    /// Must be called AFTER `runner.step_frame()`, `parry_sys.post_frame()`, and `secret_roster.post_frame()`.
    /// Tracks real damage dealt to P2 (including SecretBoost), prevents single-hit KO,
    /// regenerates HP smoothly once out of hitstun, and refills Super Meter in `Full` mode.
    void post_frame(MemoryBus& bus) noexcept;

    /// True when the compact bottom-center Training Mode / Damage HUD should be drawn.
    [[nodiscard]] bool needs_overlay() const noexcept;

    /// Renders a sleek bottom-center Training Mode & Combo Damage badge into RGBA8 canvas.
    void render_overlay_rgba(
        int canvas_w,
        int canvas_h,
        std::vector<u8>& out_rgba,
        bool clear_canvas = true) const;

    void set_show_input_history(bool on) noexcept { show_input_history_ = on; }
    [[nodiscard]] bool show_input_history() const noexcept { return show_input_history_; }
    [[nodiscard]] std::size_t input_history_count() const noexcept { return history_count_; }
    [[nodiscard]] InputHistoryEntry input_history_at(std::size_t idx) const noexcept {
        return (idx < history_count_) ? history_[idx] : InputHistoryEntry{};
    }

    void set_show_frame_data(bool on) noexcept { show_frame_data_ = on; }
    [[nodiscard]] bool show_frame_data() const noexcept { return show_frame_data_; }
    [[nodiscard]] const FrameDataInfo& frame_data() const noexcept { return fd_; }

    void set_show_hitboxes(bool on) noexcept { show_hitboxes_ = on; }
    [[nodiscard]] bool show_hitboxes() const noexcept { return show_hitboxes_; }
    [[nodiscard]] std::size_t collision_box_count() const noexcept { return box_count_; }

    /// P2 Dummy Record / Playback / Loop controls (F9 = Record/Stop, F10 = Loop/Stop, Shift+F9 = Slot).
    void toggle_dummy_record() noexcept;
    void toggle_dummy_playback(bool loop = true) noexcept;
    void stop_dummy() noexcept { dummy_state_ = DummyState::Idle; dummy_pos_ = 0u; dummy_loop_gap_ = 0u; }
    [[nodiscard]] DummyState dummy_state() const noexcept { return dummy_state_; }
    [[nodiscard]] std::size_t dummy_recorded_frames() const noexcept;
    [[nodiscard]] std::size_t dummy_recorded_frames(std::size_t slot) const noexcept {
        return (slot < kDummySlotCount) ? dummy_lens_[slot] : 0u;
    }

    // Spec 026 (Training 2.0): Multi-slot Dummy, Auto-Block & Quick Position Reset
    void set_dummy_slot_mode(DummySlotMode m) noexcept;
    [[nodiscard]] DummySlotMode dummy_slot_mode() const noexcept { return dummy_slot_mode_; }
    void cycle_dummy_slot_mode() noexcept;
    [[nodiscard]] u8 dummy_playing_slot() const noexcept { return dummy_playing_slot_; }

    void set_guard_mode(DummyGuardMode m) noexcept {
        guard_mode_ = m;
        if (m != DummyGuardMode::AfterFirstHit) state_.guard_armed = 0u;
    }
    [[nodiscard]] DummyGuardMode guard_mode() const noexcept { return guard_mode_; }
    [[nodiscard]] bool is_guard_armed() const noexcept { return state_.guard_armed != 0u; }

    /// Immediately resets P1 & P2 positions (Center / LeftCorner / RightCorner), restores HP/Meter,
    /// and clears combo/hitstun counters. Returns true if applied in active battle.
    [[nodiscard]] bool reset_positions(MemoryBus& bus, TrainingResetPos pos) noexcept;

    /// Apply P2 dummy macro recording/playback BEFORE Mvc2Team/AirDash/Roll/Parry pre_frame
    /// so recorded LB/LT shortcuts (Dash, Super Jump, Tag, Team Hyper) work identically on P2!
    void apply_dummy_pre(MemoryBus& bus) noexcept;

    [[nodiscard]] u16 p2_combo_damage() const noexcept { return state_.p2_combo_dmg; }
    [[nodiscard]] u16 p2_last_hit_damage() const noexcept { return state_.p2_last_hit_dmg; }

    [[nodiscard]] Snapshot capture() const noexcept { return state_; }
    void restore(const Snapshot& snap) noexcept { state_ = snap; }

private:
    void record_input_history(const PlayerInput& p1) noexcept;
    void update_frame_data(const MemoryBus& bus) noexcept;
    void collect_collision_boxes(const MemoryBus& bus) noexcept;

    TrainingMode mode_ = TrainingMode::Off;
    Snapshot state_{};
    Mvc2TeamSystem* teams_ = nullptr; ///< Optional 3v3 binding (host config, not rollback state)
    bool dummy_applied_this_frame_ = false;
    bool show_input_history_ = true;
    bool show_frame_data_ = true;
    bool show_hitboxes_ = false;
    std::array<InputHistoryEntry, kInputHistoryMax> history_{};
    std::size_t history_count_ = 0u;
    std::array<ScreenBox, kMaxCollisionBoxes> boxes_{};
    std::size_t box_count_ = 0u;

    // Live Frame Data tracker (host-only display telemetry, zero rollback impact)
    FrameDataInfo fd_{};
    bool fd_prev_p1_atk_ = false;
    bool fd_saw_active_ = false;
    bool fd_saw_p2_stun_ = false;
    bool fd_tracking_ = false;
    u16  fd_cur_startup_ = 0u;
    u16  fd_cur_active_ = 0u;
    i32  fd_tick_ = 0;
    i32  fd_p1_done_ = -1;
    i32  fd_p2_done_ = -1;

    // P2 Dummy Multi-Slot Record / Playback buffers (3 slots x 600 frames = ~10s each)
    [[nodiscard]] u8 pick_next_playback_slot() noexcept;

    DummyGuardMode guard_mode_ = DummyGuardMode::Off;
    DummySlotMode dummy_slot_mode_ = DummySlotMode::Slot1;
    DummyState dummy_state_ = DummyState::Idle;
    std::array<std::array<u16, kDummyMaxFrames>, kDummySlotCount> dummy_slots_{};
    std::array<std::size_t, kDummySlotCount> dummy_lens_{};
    u8 dummy_playing_slot_ = 0u;
    u8 dummy_loop_gap_ = 0u;
    std::size_t dummy_pos_ = 0u;
    u8 slot_toast_timer_ = 0u;
};

} // namespace xmvsf::hal
