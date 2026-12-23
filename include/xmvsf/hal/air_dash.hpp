#pragma once

#include <array>
#include <cstdint>
#include <vector>

#include "xmvsf/core/types.hpp"

namespace xmvsf::hal {

class MemoryBus;

/// Universal Air Dash mode (Spec 014).
enum class AirDashMode : u8 {
    Off     = 0, ///< Pure Arcade (disabled)
    TwoWay  = 1, ///< Horizontal Forward / Back air dash (Guilty Gear / SF style)
    EightWay = 2 ///< Full 8-direction air dash (MvC2 Magneto/Storm style)
};

/// Clean-Room, GGPO-deterministic Universal Air Dash system (Spec 014).
/// Grants air-dash mobility to the 15 fighters without a native Capcom air dash
/// while leaving Storm (0x04), Rogue (0x06), Magneto (0x0E), and M. Bison (0x1C) untouched.
class AirDashSystem {
public:
    static constexpr u8  kForwardFrames  = 12u; ///< Authentic Magneto/Storm forward/diag burst (~132 px @ 11 px/f)
    static constexpr u8  kBackFrames     = 12u; ///< Authentic Magneto/Storm back burst (~120 px @ 10 px/f; fits full backdash anim)
    static constexpr u8  kTapWindow      = 10u; ///< Double-tap window (frames)
    static constexpr u8  kCancelMinFrame = 2u;  ///< Earliest frame allowing attack cancel
    static constexpr u8  kVfxFrames      = 12u; ///< Output-only Capcom white dash flash duration

    struct PlayerState {
        u8  used          = 0u; ///< 1 if air dash already consumed during current jump
        u8  active_frames = 0u; ///< Remaining frames of active air dash burst (0 = inactive)
        u8  elapsed       = 0u; ///< Frames elapsed in current burst
        i8  dir_x         = 0;  ///< Burst direction X (-1, 0, +1)
        i8  dir_y         = 0;  ///< Burst direction Y (-1=down, 0=horiz, +1=up)
        i8  last_tap_dir  = 0;  ///< Last horizontal tap direction (-1, 0, +1)
        i8  last_tap_dy   = 0;  ///< Last vertical tap direction (-1, 0, +1) for 8-Way diagonal double-tap
        u8  tap_timer     = 0u; ///< Remaining frames in double-tap window
        i8  prev_dir_x    = 0;  ///< Previous frame horizontal input (-1, 0, +1)
        i8  prev_dir_y    = 0;  ///< Previous frame vertical input (-1, 0, +1)
        u8  prev_3p       = 0u; ///< Previous frame PP/3P/LB trigger state (for rising-edge detect)
        u8  prev_atk_mask = 0u; ///< Previous frame 6-button attack bitmask (for cancel detect)
        u32 saved_acc_y   = 0u; ///< Saved Capcom $20(A6) gravity restored on dash end/cancel!
        u8  vfx_timer     = 0u; ///< Remaining frames of output-only launch VFX
        u16 vfx_x         = 0u; ///< World X at dash launch (for VFX placement)
        u16 vfx_y         = 0u; ///< World Y at dash launch (for VFX placement)
        i8  vfx_dir_x     = 0;  ///< Launch direction X (for VFX orientation)
        i8  vfx_dir_y     = 0;  ///< Launch direction Y (for VFX orientation)
    };

    /// Fixed-size POD snapshot embedded in net::FullMachineState & CRC-32.
    struct Snapshot {
        u8 mode = 0u;
        std::array<PlayerState, 2> players{};
    };

    void reset() noexcept;

    void set_mode(AirDashMode mode) noexcept { mode_ = mode; }
    [[nodiscard]] AirDashMode mode() const noexcept { return mode_; }
    [[nodiscard]] bool enabled() const noexcept { return mode_ != AirDashMode::Off; }

    /// Returns true if `char_id2` (0x00..0x24 even) already has a native Capcom air dash.
    [[nodiscard]] static bool has_native_air_dash(u16 char_id2) noexcept;

    /// Step inputs and initiate/cancel air dashes before the M68k frame runs.
    void pre_frame(MemoryBus& bus) noexcept;

    /// 1-frame bitmask of players emitting a Super Jump blue sparkle cloud this frame (bit 0 = P1, bit 1 = P2).
    /// Pulsed every 2 frames during an active Universal Air Dash to spawn Capcom's native $24=0x38 $26=0x02 VFX.
    [[nodiscard]] u8 last_launch_mask() const noexcept { return last_launch_mask_; }

    /// Enforce air-dash velocity and zero gravity after the M68k frame runs.
    void post_frame(MemoryBus& bus) noexcept;

    /// Returns true when any player has an active output-only launch VFX to draw.
    [[nodiscard]] bool needs_overlay() const noexcept;

    /// Render output-only directional cyan/gold speed-burst VFX (Spec 014 RF-06).
    void render_overlay_rgba(
        const MemoryBus& bus,
        int canvas_w,
        int canvas_h,
        std::vector<u8>& out_rgba,
        bool clear_canvas = false) const;

    [[nodiscard]] Snapshot capture() const noexcept;
    void restore(const Snapshot& snap) noexcept;

    [[nodiscard]] const PlayerState& player(int idx) const noexcept {
        return players_[static_cast<std::size_t>(idx & 1)];
    }

private:
    AirDashMode mode_ = AirDashMode::Off;
    u8 last_launch_mask_ = 0u;
    std::array<PlayerState, 2> players_{};

    void apply_burst_velocity(MemoryBus& bus, u32 slot_base, const PlayerState& ps) const noexcept;
};

} // namespace xmvsf::hal
