#pragma once

#include "xmvsf/core/types.hpp"
#include "xmvsf/hal/input.hpp"
#include "xmvsf/hal/memory_bus.hpp"
#include "xmvsf/hal/ppu_regs.hpp"
#include "xmvsf/hal/ppu_renderer.hpp"

#include <array>
#include <span>
#include <vector>

namespace xmvsf::hal {

/// Extra / Secret slot in the center column of the expanded 4x5 Character Select Grid.
enum class SecretSlot : u8 {
    None       = 0,
    ZeroChunLi = 1, // Row 1 Col 2 -> Native ROM char 0x24 (Alpha / Zero Chun-Li)
    Shadow     = 2, // Row 2 Col 2 -> Custom MSHVSF-style Shadow Charlie (0x20 + Shadow palette/boost)
    Random     = 3, // Row 0 Col 2 -> Deterministic Random '?' (cycles non-duplicate playable chars)
    Akuma      = 4, // Row 3 Col 2 -> Native ROM char 0x1E (Akuma / Gouki)
};

/// Native C++20 Secret Roster Subsystem for X-Men vs. Street Fighter:
///
/// - Unlocked directly on the Character Select Screen via directional commands from Akuma (0x1E):
///     * LEFT  from Akuma -> ZERO CHUN-LI (native ROM ID 0x24, Alpha Chun-Li)
///     * RIGHT from Akuma -> SHADOW (MSHVSF-inspired Dark Charlie with glowing eyes & blue Psycho flames)
/// - Optional balanced combat upgrades (`boost_enabled`):
///     * SHADOW:      +30% Psycho Power bonus damage, +30% movement speed, +33% attack speed, faster Super charge
///     * ZERO CHUN-LI: +25% Alpha Combo bonus damage, +25% movement speed, +25% attack speed, faster Super & tag recovery
/// - Fully toggleable (`enabled`) in the Pause Menu (`xmvsf_config.ini`); when OFF, pure Arcade behavior.
/// - Fully deterministic POD `Snapshot` for SaveState / LoadState / GGPO Rollback.
class SecretRoster {
public:
    struct Snapshot {
        std::array<u8, 2> hover_slot{};        // SecretSlot per player (P1, P2)
        std::array<u8, 2> lock_flash_slot{};   // SecretSlot recently locked (for select lock-in flash)
        std::array<u8, 2> team_shadow{};       // 1 if P1/P2 team contains Shadow (char 0x20)
        std::array<u8, 2> cursor_row{3u, 3u};  // 4x5 grid row (0..3) per player
        std::array<u8, 2> cursor_col{0u, 3u};  // 4x5 grid col (0..4) per player
        std::array<u8, 2> cursor_init{};       // 1 once synced on Character Select entry
        std::array<u8, 2> prev_up{};
        std::array<u8, 2> prev_left{};
        std::array<u8, 2> prev_right{};
        std::array<u8, 2> prev_down{};
        std::array<u8, 2> prev_picking_first{};
        std::array<u8, 2> prev_state_word{};
        std::array<u16, 2> random_char{0x0000u, 0x0012u};
        std::array<u16, 4> prev_hp{};
        std::array<i32, 4> prev_x{};
        u32 anim_frame = 0;
        u32 battle_ticks = 0;
        u8 in_char_select = 0;
        u8 on_akuma_mask = 0;                  // bit 0 = P1 on Akuma, bit 1 = P2 on Akuma
        std::array<u8, 2> dup_warn_timer{};    // brief flash if player already picked duplicate on team
    };

    SecretRoster() = default;

    void reset() noexcept;

    void set_enabled(bool enabled) noexcept {
        enabled_ = enabled;
        if (!enabled_) reset();
    }
    [[nodiscard]] bool is_enabled() const noexcept { return enabled_; }

    void set_boost_enabled(bool boost) noexcept { boost_enabled_ = boost; }
    [[nodiscard]] bool is_boost_enabled() const noexcept { return boost_enabled_; }

    /// Must be called immediately BEFORE `runner.step_frame()` (or `step_one_cps2_frame`).
    /// Reads current select screen state and intercepts Left/Right from Akuma cleanly.
    /// May mask directional bits in `bus.input()` while hovering a secret slot so the
    /// original M68k grid table does not jump away.
    void pre_frame(MemoryBus& bus) noexcept;

    /// Must be called immediately AFTER `runner.step_frame()` (or `step_one_cps2_frame`).
    /// Latches Shadow lock-ins on select screen and applies optional combat boosts in battle.
    void post_frame(MemoryBus& bus) noexcept;

    /// Applies real-time CPS-2 brightness-preserving Shadow palette overrides (dark obsidian silhouette,
    /// glowing eyes, electric-blue Psycho Power projectiles) to `live_pal` without corrupting VRAM.
    void apply_palette_overrides(
        const MemoryBus& bus,
        std::span<Rgba8, kCps2PaletteColors> live_pal) const noexcept;

    /// Returns 0..2 OBJ suppression regions to hide duplicate lower-grid 1P/2P cursor sprites
    /// on Chun-Li / Charlie when a player is hovering a secret slot beside Akuma.
    [[nodiscard]] std::size_t get_suppress_regions(
        int canvas_w,
        std::array<ObjSuppressRegion, 2>& out) const noexcept;

    /// Renders the secret character windows natively into the CPS-2 indexed framebuffer (`fb`) + `live_pal`
    /// using the real Capcom CPS-2 GFX sprites (`0x1B9AF`/`0x1B9BF` frame, `0x1BA5C` Chun-Li, `0x1BA7D` Akuma,
    /// `0x1BA50` Charlie, `0x1BB9A`/`0x1BB9D` 1P/2P cursors) — true secret style appearing when a player
    /// reaches Akuma / Zero Chun-Li / Shadow, automatically filtered by Bilinear / CRT / Scanlines shaders!
    void render_native_select_slots(
        const MemoryBus& bus,
        std::span<const u8> gfx_4bpp,
        int width,
        int height,
        std::vector<u16>& fb,
        std::span<Rgba8, kCps2PaletteColors> live_pal) const noexcept;

    /// True if SecretRoster wants to draw the compact `SHADOW` / `ZERO CHUN` nameplate over the preview text.
    [[nodiscard]] bool needs_overlay() const noexcept;

    /// Renders ONLY the compact `SHADOW` / `ZERO CHUN` nameplate over the preview sprite name text
    /// when a player is actively hovering/locking a secret character.
    void render_overlay_rgba(
        const MemoryBus& bus,
        int canvas_w,
        int canvas_h,
        std::vector<u8>& out_rgba,
        bool clear_canvas = true) const;

    [[nodiscard]] bool is_secret_row_visible() const noexcept {
        return enabled_ && (state_.in_char_select != 0u);
    }

    [[nodiscard]] bool is_in_char_select() const noexcept { return state_.in_char_select != 0u; }
    [[nodiscard]] SecretSlot hover_slot(int player) const noexcept {
        return static_cast<SecretSlot>(state_.hover_slot[static_cast<std::size_t>(player & 1)]);
    }
    [[nodiscard]] u8 cursor_row(int player) const noexcept {
        return state_.cursor_row[static_cast<std::size_t>(player & 1)];
    }
    [[nodiscard]] u8 cursor_col(int player) const noexcept {
        return state_.cursor_col[static_cast<std::size_t>(player & 1)];
    }
    [[nodiscard]] bool team_has_shadow(int player) const noexcept {
        return state_.team_shadow[static_cast<std::size_t>(player & 1)] != 0u;
    }
    /// 1-frame bitmask of players whose 4x5 cursor moved this frame (bit 0 = P1, bit 1 = P2).
    /// Used by runtime to trigger Capcom's authentic QSound cursor-move SFX (sub_078A5C).
    [[nodiscard]] u8 last_cursor_move_mask() const noexcept { return last_cursor_move_mask_; }

    [[nodiscard]] Snapshot capture() const noexcept { return state_; }
    void restore(const Snapshot& snap) noexcept { state_ = snap; }

private:
    bool enabled_ = true;
    bool boost_enabled_ = true;
    u8 last_cursor_move_mask_ = 0u;
    Snapshot state_{};
};

} // namespace xmvsf::hal
