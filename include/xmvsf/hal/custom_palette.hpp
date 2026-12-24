#pragma once

#include "xmvsf/core/types.hpp"
#include "xmvsf/hal/input.hpp"
#include "xmvsf/hal/memory_bus.hpp"
#include "xmvsf/hal/ppu_regs.hpp"

#include <array>
#include <filesystem>
#include <span>
#include <vector>

namespace xmvsf::hal {

/// Clean-Room Native C++20 6-Button Custom Character Color System for XMVSF: Hyper Reborn.
///
/// Expands the original 2 arcade colors (Punch / Kick) to 6 selectable colors per fighter:
///   - LP (Color 1): Native Arcade P1
///   - MP (Color 2): Native Arcade P2
///   - HP (Color 3): Extra Theme 1 (Classic HQ / SFA / Dark)
///   - LK (Color 4): Extra Theme 2 (X-Force / Crimson / Iconic)
///   - MK (Color 5): Extra Theme 3 (Sapphire / Emerald / Royal)
///   - HK (Color 6): Extra Theme 4 (Hyper Gold / Obsidian Special)
///
/// Features:
/// - Live preview cycling on Character Select via Assist1/Assist2 (LB/LT; P1 Q/E, P2 Num0/Num.)
/// - Works across 2v2 Arcade & 3v3 MvC2 (Character Select, VS Screen, Live Battle, Tag-In, Assists, Victory)
/// - Preserves CPS-2 hardware fade brightness, Super flashes, and elemental/hit flashes
/// - Optional user-editable overrides in `extracted/palettes/custom_colors.ini` (RGB hex)
/// - 100% deterministic POD `Snapshot` for SaveState / LoadState / GGPO Rollback
class CustomPaletteSystem {
public:
    static constexpr u8 kColorCount = 6u; // 0..5 -> C1..C6
    static constexpr std::size_t kMaxCharSlots = 19u; // char_id / 2 (0..18 -> 0x00..0x24)

    struct Snapshot {
        // Selected color index (0..5 = C1..C6) per team (0=P1, 1=P2) and per char_id/2 (0..18).
        // Indexing by (team, char_idx) automatically follows every fighter across 2v2, 3v3,
        // Tag-In swaps, Assists, VS Screen, and Victory Screen!
        std::array<std::array<u8, kMaxCharSlots>, 2> team_char_color{};
        std::array<u8, 2> preview_color{};      // 0..5 live preview color on Character Select
        std::array<u8, 2> preview_active{};     // 1 if player explicitly cycled LB/LT preview
        std::array<u16, 2> prev_hover_char{0xFFFFu, 0xFFFFu};
        std::array<u8, 2> prev_assist1{};
        std::array<u8, 2> prev_assist2{};
        std::array<u8, 2> prev_picking_first{};
        std::array<u8, 2> prev_state_word{};
        u8 in_char_select = 0u;
    };

    CustomPaletteSystem() = default;

    void reset() noexcept;

    void set_enabled(bool enabled) noexcept {
        enabled_ = enabled;
        if (!enabled_) reset();
    }
    [[nodiscard]] bool is_enabled() const noexcept { return enabled_; }

    /// Optional loader for user-editable `extracted/palettes/custom_colors.ini`.
    /// Format:
    ///   [char_00_c3]  ; char_id hex (00..24) and color slot c3..c6
    ///   colors = #RRGGBB, #RRGGBB, ... (up to 15 colors, indices 0..14)
    /// Returns number of custom palettes loaded (0 if file absent).
    std::size_t load_user_palettes(const std::filesystem::path& ini_path) noexcept;

    /// Call immediately BEFORE `runner.step_frame()` (after SecretRoster::pre_frame).
    /// Handles LB/LT live preview cycling and 6-button (LP..HK) color capture on confirm.
    void pre_frame(MemoryBus& bus) noexcept;

    /// Call immediately AFTER `runner.step_frame()`.
    void post_frame(MemoryBus& bus) noexcept;

    /// Applies brightness-preserving CPS-2 palette overrides to `live_pal` (OBJ palettes 12..23)
    /// without mutating VRAM. Must be called BEFORE `SecretRoster::apply_palette_overrides` and
    /// `ParrySystem::apply_palette_overrides` so Shadow & Parry flashes stay authoritative.
    void apply_palette_overrides(
        const MemoryBus& bus,
        std::span<Rgba8, kCps2PaletteColors> live_pal) const noexcept;

    /// Applies `(team, char_id)`'s custom C3..C6 color directly to an arbitrary host LUT slot
    /// (e.g. `live_pal[232]` / `live_pal[234]` for the 3rd fighter on the Stage Presentation Map)
    /// using Capcom's official P1 ROM palette + `bright` (0..15) fade level.
    void apply_host_palette(
        const MemoryBus& bus,
        u32 host_pal_slot,
        u16 char_id,
        int team,
        u8 bright,
        std::span<Rgba8, kCps2PaletteColors> live_pal) const noexcept;

    /// True when a compact `C1..C6` Spec 022 color badge should be drawn on Character Select.
    [[nodiscard]] bool needs_overlay() const noexcept;

    /// Renders compact Spec 022 `C1..C6` color indicator badge(s) on Character Select.
    void render_overlay_rgba(
        const MemoryBus& bus,
        int canvas_w,
        int canvas_h,
        std::vector<u8>& out_rgba,
        bool clear_canvas = true) const;

    /// Returns selected color index (0..5) for `(team, char_id)`.
    [[nodiscard]] u8 color_for(int team, u16 char_id) const noexcept;

    /// Returns human-readable short name for `(char_id, color_idx)`.
    [[nodiscard]] static const char* theme_name(u16 char_id, u8 color_idx) noexcept;

    [[nodiscard]] Snapshot capture() const noexcept { return state_; }
    void restore(const Snapshot& snap) noexcept { state_ = snap; }

private:
    struct UserPaletteOverride {
        bool valid = false;
        std::array<u16, 15> rgb12{}; // 12-bit CPS-2 RGB (0x0RGB) for indices 0..14
    };

    bool enabled_ = true;
    Snapshot state_{};
    // Optional user-loaded overrides: [char_idx 0..18][slot 0..3 -> C3..C6]
    std::array<std::array<UserPaletteOverride, 4>, kMaxCharSlots> user_overrides_{};
};

} // namespace xmvsf::hal
