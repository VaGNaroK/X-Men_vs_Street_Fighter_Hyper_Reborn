#pragma once

#include <array>
#include <cstdint>
#include <vector>

#include "xmvsf/core/types.hpp"

namespace xmvsf::hal {

class MemoryBus;

/// Combo Breaker mode (Spec 021).
enum class ComboBreakerMode : u8 {
    Off = 0, ///< Pure Arcade (disabled)
    On  = 1  ///< Active: MP+MK during hitstun/juggle costs 1 Super stock
};

/// Clean-Room, GGPO-deterministic Combo Breaker system (Spec 021).
/// When taking a combo (ground or air hitstun/juggle) with >= 1 Super stock,
/// pressing MP+MK spends 1 stock to break free with the character's native
/// Guard + Shield VFX (frames 1..8) followed by Advancing Guard Pushblock (frames 9..22),
/// dealing Heavy-Punch damage (~14 HP) if the attacker is not blocking and launching
/// the attacker across the screen into a wall-splat and knockdown.
class ComboBreakerSystem {
public:
    static constexpr u8  kGuardPhaseEnd      = 0u;  ///< Unused: Bank 0x0E already starts in guard brace and transitions to push
    static constexpr u8  kTotalDefenderFrames = 20u;///< Frames 1..20: 100% native ROM Bank 0x0E 3P Advancing Guard animation
    static constexpr u8  kCalloutFrames      = 56u; ///< Stylish XMVSF "COMBO BREAK!" arcade callout duration
    static constexpr u8  kCooldownFrames     = 16u; ///< Post-breaker cooldown
    static constexpr u8  kSimultaneousWindow = 3u;  ///< Tolerance window for MP+MK press
    static constexpr u16 kBreakerDamageHp    = 7u;  ///< Balanced shockwave damage (half of Heavy Punch, 144 HP scale)
    static constexpr u8  kPushbackFrames     = 14u; ///< Authentic Advancing-Guard horizontal pushback duration (no air stall!)
    static constexpr u8  kWallSplatFrames    = 0u;  ///< Unused (kept for ABI/spec compatibility)
    static constexpr u8  kKnockdownFrames    = 0u;  ///< Unused (opponent keeps native control & gravity like 3P pushblock)
    static constexpr u8  kMaxLaunchFrames    = 14u; ///< Cap on horizontal pushback frames
    static constexpr u8  kProjectileSpamThreshold = 3u; ///< Allow Combo Breaker on grounded ranged projectiles after > 3 repeats
    static constexpr u8  kSpecialRepeatWindow     = 180u; ///< 3-second rolling window for consecutive opponent specials/projectiles
    static constexpr i32 kMeleeBreakRangePx       = 110;  ///< Close-range combos (e.g. Cyclops c.MK -> Shoryuken) always breakable

    enum class LaunchPhase : u8 {
        None      = 0,
        Hold      = 1, ///< Held/interrupted during defender's 8f Guard Shield phase
        Flying    = 2, ///< Flying backward at high speed toward opposite wall
        WallSplat = 3, ///< Slammed into opposite wall (brief splat pause + VFX)
        Falling   = 4, ///< Bouncing down from wall to ground_y
        Knockdown = 5  ///< Lying knocked down on floor before clean stand-up
    };

    struct DefenderState {
        u8  active           = 0u;
        u8  frame            = 0u; ///< 1..kTotalDefenderFrames
        u8  in_air           = 0u; ///< 1 if broken while airborne
        i8  facing_dir       = 1;  ///< +1 facing right, -1 facing left
        u8  cooldown         = 0u;
        u8  prev_mp          = 0u;
        u8  prev_mk          = 0u;
        u8  mp_recent        = 0u;
        u8  mk_recent        = 0u;
        u8  swallow_mp_mk    = 0u;
        u16 guard_kf_count   = 0u;
        u16 push_kf_count    = 0u;
        u32 guard_seq_addr   = 0u;
        u32 push_seq_addr    = 0u;
        u32 saved_acc_y      = 0u;
        u8  vfx_timer        = 0u;
        u8  opp_special_count   = 0u; ///< Consecutive opponent specials/projectiles within kSpecialRepeatWindow
        u8  opp_special_window  = 0u; ///< Remaining frames before opp_special_count decays to 0
        u8  opp_prev_special    = 0u; ///< 1 if opponent was executing a special move last frame
        u8  opp_last_special_id = 0u; ///< Last opponent $D6 special ID (detects back-to-back special cancels)
    };

    struct LaunchState {
        u8  phase            = 0u; ///< LaunchPhase
        u8  timer            = 0u;
        i8  dir_x            = 0;  ///< Direction flying away from defender (+1 right, -1 left)
        i16 vel_y_fp8        = 0;  ///< Vertical velocity in 8.8 fixed point (negative = UP)
        i16 prev_x           = 0;  ///< Previous frame world X to detect native M68k wall clamp immediately
        u16 ground_y         = 200u;
        u16 fly_kf_count     = 0u;
        u16 fall_kf_count    = 0u;
        u16 down_kf_count    = 0u;
        u32 fly_seq_addr     = 0u;
        u32 fall_seq_addr    = 0u;
        u32 down_seq_addr    = 0u;
        u8  wall_vfx_timer   = 0u;
        u16 wall_vfx_x       = 0u;
        u16 wall_vfx_y       = 0u;
    };

    struct Snapshot {
        u8 mode = 0u;
        std::array<DefenderState, 2> defenders{};
        std::array<LaunchState, 2>   launches{};
    };

    void reset() noexcept;

    void set_mode(ComboBreakerMode mode) noexcept { mode_ = mode; }
    [[nodiscard]] ComboBreakerMode mode() const noexcept { return mode_; }
    [[nodiscard]] bool enabled() const noexcept { return mode_ != ComboBreakerMode::Off; }

    [[nodiscard]] static bool is_eligible_char(u16 char_id2) noexcept;

    /// Detect MP+MK during hitstun/juggle, consume 1 Super stock, drive defender & launched attacker.
    /// Returns a 2-bit player mask (bit 0 = P1, bit 1 = P2) on the exact frame a Combo Breaker triggers
    /// so the host can spawn Capcom's native Advancing Guard ring VFX (sub_06B7F2).
    u8 pre_frame(MemoryBus& bus) noexcept;

    /// Re-assert defender invulnerability and opponent helplessness after M68k step.
    void post_frame(MemoryBus& bus) noexcept;

    [[nodiscard]] bool needs_overlay() const noexcept;

    /// Render Capcom-style blue-white Guard Shield, expanding Advancing Guard wave, and wall-splat burst.
    void render_overlay_rgba(
        const MemoryBus& bus,
        int canvas_w,
        int canvas_h,
        std::vector<u8>& out_rgba,
        bool clear_canvas = false) const;

    [[nodiscard]] Snapshot capture() const noexcept;
    void restore(const Snapshot& snap) noexcept;

    [[nodiscard]] const DefenderState& defender(int idx) const noexcept {
        return defenders_[static_cast<std::size_t>(idx & 1)];
    }
    [[nodiscard]] const LaunchState& launch(int idx) const noexcept {
        return launches_[static_cast<std::size_t>(idx & 1)];
    }

private:
    ComboBreakerMode mode_ = ComboBreakerMode::Off;
    std::array<DefenderState, 2> defenders_{};
    std::array<LaunchState, 2>   launches_{};
};

} // namespace xmvsf::hal
