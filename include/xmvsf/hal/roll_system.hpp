#pragma once

#include <array>
#include <cstdint>
#include <vector>

#include "xmvsf/core/types.hpp"

namespace xmvsf::hal {

class MemoryBus;

/// KOF-style Ground Roll / Emergency Evade mode (Spec 020).
enum class RollMode : u8 {
    Off      = 0, ///< Pure Arcade (disabled)
    Classic  = 1, ///< Neutral ground Roll only (LP+MP without HP)
    KofGuard = 2  ///< Neutral Roll + Guard Cancel Roll (1 Super stock while blocking)
};

/// Clean-Room, GGPO-deterministic KOF-style Roll / Dodge & Ground Tech Roll system (Spec 020).
/// Reuses each fighter's authentic Capcom crouch transition (Bank 0x0A) followed by
/// their native Ground Tech Roll animation (Bank 0x24: D1=0x04 Forward, D1=0x02 Back)
/// from ROM table 0x0008A918 / 0x0008A9D6, with strike/projectile invincibility (+0x83=0),
/// opponent cross-through (+0x7C=0), punishable recovery, optional Guard Cancel Roll,
/// and buffered Ground Tech Roll (Ukemi) on LP+MP upon knockdown impact ($134 != 0).
class RollSystem {
public:
    static constexpr u8 kTotalFrames         = 26u; ///< Total ground roll duration (~0.43s @ 59.64 Hz)
    static constexpr u8 kCrouchStartupEnd    = 3u;  ///< Frames 1..3: crouch-down preparation (standing roll)
    static constexpr u8 kRollAnimEnd         = 26u; ///< Frames 4..26: native tech-roll -> stand-up animation
    static constexpr u8 kInvulnEnd           = 19u; ///< Frames 1..19: invincible (+0x83 = 0x00)
    static constexpr u8 kCrossThroughEnd     = 21u; ///< Frames 1..21: pushbox disabled (+0x7C = 0)
    static constexpr u8 kTechTotalFrames     = 22u; ///< Total Ground Tech Roll (Ukemi) duration (~0.37s)
    static constexpr u8 kTechInvulnEnd       = 17u; ///< Frames 1..17: invincible during Ground Tech Roll
    static constexpr u8 kTechCrossThroughEnd = 18u; ///< Frames 1..18: cross-through during Ground Tech Roll
    static constexpr u8 kTechBufferFrames    = 20u; ///< Pre-landing LP+MP input buffer (~335 ms)
    static constexpr u8 kTechLateWindow      = 6u;  ///< Reserved (Posture==6 accepts LP+MP anytime while alive)
    static constexpr u8 kTechCalloutFrames   = 32u; ///< Spec 022 "TECH ROLL!" arcade callout duration
    static constexpr u8 kCooldownFrames      = 4u;  ///< Anti-spam cooldown after roll ends
    static constexpr u8 kSimultaneousWindow  = 6u;  ///< Frame tolerance (~83ms) for LP+MP press on gamepads
    static constexpr u8 kVfxFrames           = 18u; ///< Output-only KOF flash/trail VFX duration

    struct PlayerState {
        u8  active          = 0u; ///< 1 while roll is executing
        u8  frame           = 0u; ///< Current roll frame (1..kTotalFrames / kTechTotalFrames)
        i8  dir_x           = 0;  ///< World movement direction (+1 right, -1 left)
        u8  is_forward      = 0u; ///< 1 = forward roll, 0 = back roll
        u8  is_guard_cancel = 0u; ///< 1 = launched via Guard Cancel Roll (1 Super stock)
        u8  is_tech_roll    = 0u; ///< 1 = launched via Ground Tech Roll (Ukemi) on knockdown impact
        u8  tech_buffer     = 0u; ///< Buffered LP+MP frames remaining while falling into knockdown
        u8  tech_dir_fwd    = 0u; ///< 1 = holding Forward when buffering Tech Roll, 0 = Back (default)
        u8  tech_late       = 0u; ///< Post-impact forgiveness frames remaining on techable knockdown
        u8  tech_callout    = 0u; ///< Output-only Spec 022 "TECH ROLL!" callout timer
        u8  cooldown        = 0u; ///< Remaining post-roll cooldown frames
        u8  prev_lp         = 0u; ///< Previous frame LP state
        u8  prev_mp         = 0u; ///< Previous frame MP state
        u8  lp_recent       = 0u; ///< Tolerance timer for LP pressed slightly before MP
        u8  mp_recent       = 0u; ///< Tolerance timer for MP pressed slightly before LP
        u8  swallow_lp_mp   = 0u; ///< 1 to swallow LP/MP until both are released (zero stray punches)
        u16 roll_kf_count   = 0u; ///< Number of keyframes in selected 0x24 roll sequence
        u16 crouch_kf_count = 0u; ///< Number of keyframes in 0x0A/0x08 crouch sequence
        u32 roll_seq_addr   = 0u; ///< ROM address of Bank 0x24 tech-roll sequence
        u32 crouch_seq_addr = 0u; ///< ROM address of Bank 0x0A crouch transition sequence
        u32 recover_seq_addr = 0u;///< ROM address of Bank 0x0A/0x0A crouch recovery pose
        u32 box_table_addr  = 0u; ///< ROM 0x0008A9D6[char_id2 * 2]
        u32 saved_sprite_ptr = 0u;///< Original $40(A6) sprite ptr restored on roll finish
        u16 saved_anim_timer = 1u;///< Original $3E(A6) anim timer restored on roll finish
        u32 saved_hurt_74    = 0u;///< Original $74/$76 hurtboxes (zeroed during i-frames per sub_010FB4)
        u32 saved_hurt_78    = 0u;///< Original $78/$7A hurtboxes (zeroed during i-frames per sub_010FB4)
        u8  vfx_timer       = 0u; ///< Output-only visual flash/trail timer
        u8  vfx_guard       = 0u; ///< 1 if VFX should use golden Guard Cancel tint
        u16 vfx_x           = 0u; ///< World X at roll start/trail
        u16 vfx_y           = 0u; ///< World Y at roll start/trail
        i8  vfx_dir_x       = 0;  ///< Trail direction X
    };

    /// Fixed-size POD snapshot embedded in net::FullMachineState & CRC-32.
    struct Snapshot {
        u8 mode = 0u;
        std::array<PlayerState, 2> players{};
    };

    void reset() noexcept;

    void set_mode(RollMode mode) noexcept { mode_ = mode; }
    [[nodiscard]] RollMode mode() const noexcept { return mode_; }
    [[nodiscard]] bool enabled() const noexcept { return mode_ != RollMode::Off; }

    /// Returns true if `char_id2` (0x00..0x24 even) supports KOF Roll (all 18 playable fighters; excludes Apocalypse 0x10).
    [[nodiscard]] static bool is_roll_eligible_char(u16 char_id2) noexcept;

    /// Detect LP+MP (without HP), swallow buttons, and apply roll physics/animation/i-frames before M68k runs.
    void pre_frame(MemoryBus& bus) noexcept;

    /// Enforce post-step invulnerability/cross-through flags and clean recovery after M68k runs.
    void post_frame(MemoryBus& bus) noexcept;

    /// Returns true when any player has an active output-only KOF roll VFX to draw.
    [[nodiscard]] bool needs_overlay() const noexcept;

    /// Render output-only KOF cyan (normal roll) / gold (guard cancel roll) speed-trail VFX.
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
    RollMode mode_ = RollMode::Off;
    std::array<PlayerState, 2> players_{};

    void apply_roll_frame_to_bus(MemoryBus& bus, u32 slot_base, u32 opp_base, const PlayerState& ps) const noexcept;
};

} // namespace xmvsf::hal
