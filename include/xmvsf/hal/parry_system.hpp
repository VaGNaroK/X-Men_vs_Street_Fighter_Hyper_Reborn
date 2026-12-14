#pragma once

#include "xmvsf/core/types.hpp"
#include "xmvsf/hal/memory_bus.hpp"
#include "xmvsf/hal/ppu_regs.hpp"

#include <array>
#include <span>
#include <vector>

namespace xmvsf::hal {

/// Street Fighter III: 3rd Strike Parry timing modes.
enum class ParryMode : u8 {
    Off     = 0, // Pure Arcade XMVSF (Parry disabled)
    Classic = 1, // Authentic SF3: 3rd Strike timing (10f ground / 8f air)
    Easy    = 2, // Accessible Turbo-tuned timing (15f ground / 12f air)
};

/// Native C++20 Street Fighter III: 3rd Strike Parry Subsystem for XMVSF.
///
/// Uses Capcom's native `$147(A6)` guard eligibility hook (`sub_01585A` + `sub_0157FA`,
/// which automatically excludes throws, unblockables, hitstun, and recovery frames):
/// - Tap Forward (neutral -> forward) for High / Mid / Projectile / Super / Air Parry
/// - Tap Down (neutral -> down) on ground for Low Parry
/// - On successful Parry:
///     * 0 damage (restores green HP `$210` & red cap `$21A` — zero chip!)
///     * 12f Parry Freeze with authentic SF3 electric-cyan fighter flash & metallic SFX
///     * Cancels pushback & blockstun (`$3E=1`, `$13A=0`, `$F1=0`) for real punish frame advantage
///     * +14 Super Combo meter gain
///     * Instant cooldown reset for multi-hit Hyper Combo Chain Parries (Evo Moment #37!)
/// - 100% deterministic POD `Snapshot` for SaveState / LoadState / GGPO Rollback.
class ParrySystem {
public:
    enum class WindowType : u8 {
        None    = 0,
        HighMid = 1, // Forward tap (High, Mid, Projectiles, Supers, Air)
        Low     = 2, // Down tap (Low sweeps & Mid)
    };

    struct Snapshot {
        std::array<u8, 2> window_frames{};    // Remaining active Parry window frames
        std::array<u8, 2> window_type{};      // WindowType per team
        std::array<u8, 2> cooldown_frames{};  // Anti-spam cooldown (cleared on successful Parry!)
        std::array<u8, 2> armed_slot{0xFFu, 0xFFu};       // Fighter slot (0..3) where we armed $147, or 0xFF
        std::array<u8, 2> prev_forward{};
        std::array<u8, 2> prev_down{};
        std::array<u16, 2> pre_hp{};
        std::array<u16, 2> pre_red_hp{};
        std::array<u8, 2> pre_guard_cnt{};
        std::array<u8, 2> flash_timer{};      // Electric-cyan SF3 fighter flash (0..14)
        std::array<u8, 2> release_timer{};    // Ensures crisp guard-exit after Parry Freeze
        std::array<u8, 2> chain_count{};      // Multi-hit Parry streak (1, 2, 3...)
        std::array<u8, 2> chain_timer{};      // HUD callout timer (0..75)
        std::array<u8, 2> last_parry_kind{};  // 0=normal, 1=air, 2=low
        std::array<i16, 2> spark_x{};         // Screen X of Parry spark
        std::array<i16, 2> spark_y{};         // Screen Y of Parry spark
        std::array<u32, 2> parry_spr_ptr{};   // LP sprite ptr stamped during Parry Freeze (SF3 arm-deflect pose)
        u8 last_triggered_mask = 0u;          // 2-bit mask (bit0=P1, bit1=P2) on exact Parry trigger frame
        u32 total_parries = 0;
    };

    ParrySystem() = default;

    void reset() noexcept;

    void set_mode(ParryMode mode) noexcept {
        mode_ = mode;
        if (mode_ == ParryMode::Off) reset();
    }
    [[nodiscard]] ParryMode mode() const noexcept { return mode_; }
    [[nodiscard]] bool is_enabled() const noexcept { return mode_ != ParryMode::Off; }

    /// Must be called immediately BEFORE `runner.step_frame()`.
    /// Tracks Forward/Down tap edges, cancels window if player presses an attack button,
    /// snapshots pre-hit HP/guard counter, and arms Capcom's `$147(A6)` hook while active.
    void pre_frame(MemoryBus& bus) noexcept;

    /// Must be called immediately AFTER `runner.step_frame()`.
    /// Detects exact Parry contact (`$11C` increment), validates High/Low/Air height,
    /// zeroes damage/pushback/blockstun, grants Super Meter, and triggers Flash + SFX.
    /// Returns the chain count (>0) if a Parry succeeded on this frame, else 0.
    u8 post_frame(MemoryBus& bus) noexcept;

    /// Applies SF3 electric-cyan/white fighter palette flash to `live_pal` during Parry Freeze.
    void apply_palette_overrides(
        const MemoryBus& bus,
        std::span<Rgba8, kCps2PaletteColors> live_pal) const noexcept;

    /// True if Parry spark or `PARRY!` / `2X PARRY!` HUD callout is active.
    [[nodiscard]] bool needs_overlay() const noexcept;

    /// Renders SF3 electric-cyan Parry spark ring & arcade `PARRY!` callout into RGBA8 canvas.
    void render_overlay_rgba(
        int canvas_w,
        int canvas_h,
        std::vector<u8>& out_rgba,
        bool clear_canvas = true) const;

    [[nodiscard]] u8 chain_count(int team) const noexcept {
        return state_.chain_count[static_cast<std::size_t>(team & 1)];
    }
    [[nodiscard]] u8 window_frames(int team) const noexcept {
        return state_.window_frames[static_cast<std::size_t>(team & 1)];
    }
    [[nodiscard]] u32 total_parries() const noexcept { return state_.total_parries; }
    [[nodiscard]] u8 last_triggered_mask() const noexcept { return state_.last_triggered_mask; }

    [[nodiscard]] Snapshot capture() const noexcept { return state_; }
    void restore(const Snapshot& snap) noexcept { state_ = snap; }

private:
    ParryMode mode_ = ParryMode::Classic;
    Snapshot state_{};
};

} // namespace xmvsf::hal
