#pragma once

#include "xmvsf/core/types.hpp"
#include "xmvsf/hal/memory_bus.hpp"
#include "xmvsf/hal/ppu_regs.hpp"

#include <array>
#include <filesystem>
#include <span>
#include <string>
#include <vector>

namespace xmvsf::hal {

struct PpuRenderStats {
    u32 scroll1_pixels = 0;
    u32 scroll2_pixels = 0;
    u32 scroll3_pixels = 0;
    u32 sprites_drawn  = 0;
    u32 sprite_pixels  = 0;
};

/// Optional OBJ sprite suppression filter (screen-space rectangle + palette index)
/// used to hide duplicate lower-grid cursors when selecting native secret slots.
struct ObjSuppressRegion {
    int x0 = 0;
    int y0 = 0;
    int x1 = 0;
    int y1 = 0;
    u8 pal = 0;
};

/// Decoded active CPS-2 OBJ sprite descriptor for inspection (`Spec 013 RF-06`).
struct ObjSpriteInfo {
    u16 index = 0;
    int screen_x = 0;
    int screen_y = 0;
    int width = 16;
    int height = 16;
    u32 code = 0;
    u8 pal = 0;
    u8 prio = 0;
    bool flip_x = false;
    bool flip_y = false;
    bool fixed_pos = false;
    bool suppressed = false;
};

/// Output-only PPU layer visibility mask (`Spec 013 RF-09`).
/// Toggling layers off affects ONLY rendered pixels — never VRAM, CRAM, or simulation state.
struct PpuLayerMask {
    bool scroll1 = true;
    bool scroll2 = true;
    bool scroll3 = true;
    bool obj     = true;
};

/// Complete Capcom CPS-2 PPU Renderer (Scroll 1 8x8, Scroll 2 16x16 + Rowscroll,
/// Scroll 3 32x32, and OBJ Multi-Tile Sprites with 8-level priority interleaving).
///
/// Outputs a 16-bit indexed framebuffer (`lo = color_idx 0..15`, `hi = subpalette 0..255`)
/// compatible directly with `VideoGL::upload_indexed_frame()` and live GPU palette lookup.
class PpuRenderer {
public:
    /// Renders one complete CPS-2 frame into `out_indexed_fb` (`width * height` pixels).
    /// Supports native 384x224 AND expanded widescreen widths (e.g. 480x224 centered around CPS-2 X=256).
    PpuRenderStats render_frame(
        const MemoryBus& bus,
        std::span<const u8> gfx_4bpp,
        int width,
        int height,
        std::vector<u16>& out_indexed_fb,
        std::span<const ObjSuppressRegion> suppress_objs = {});

    /// Output-only layer visibility toggles (`RF-09`, all true by default).
    void set_layer_mask(PpuLayerMask mask) noexcept { layer_mask_ = mask; }
    [[nodiscard]] PpuLayerMask layer_mask() const noexcept { return layer_mask_; }

    /// Output-only sprite suppression by OBJ table index (`RF-08`, generalizes `ObjSuppressRegion`).
    /// Affects ONLY the rendered image; OBJ RAM and simulation remain untouched.
    static constexpr std::size_t kMaxObjEntries = 1024u;
    void set_sprite_suppressed(std::size_t index, bool suppressed) noexcept;
    [[nodiscard]] bool is_sprite_suppressed(std::size_t index) const noexcept;
    void clear_suppressed_sprites() noexcept;
    [[nodiscard]] std::size_t suppressed_sprite_count() const noexcept { return suppressed_count_; }

    /// Returns a list of all active OBJ sprites currently in `bus.active_obj_ram()` (`RF-06`).
    [[nodiscard]] std::vector<ObjSpriteInfo> inspect_active_sprites(
        const MemoryBus& bus,
        int width,
        int height) const;

    /// Renders colored bounding boxes and sprite indices over active OBJ sprites into an RGBA8 overlay (`RF-07`).
    /// Strictly output-only (never touches VRAM, CRAM, OBJ RAM, or Work RAM).
    void render_sprite_inspector_rgba(
        const MemoryBus& bus,
        int width,
        int height,
        std::vector<u8>& out_rgba,
        bool clear_canvas = true,
        int highlight_index = -1) const;

    /// Renders a decoded `gfx_4bpp` 16x16 CPS-2 tile grid into an RGBA8 overlay (`Spec 013 RF-10`).
    /// Strictly output-only (zero writes to VRAM/CRAM/Work RAM).
    static void render_tile_viewer_rgba(
        std::span<const u8> gfx_4bpp,
        std::span<const Rgba8, kCps2PaletteColors> live_palette,
        u32 base_tile,
        u8 pal_index,
        int width,
        int height,
        std::vector<u8>& out_rgba,
        bool clear_canvas = true);

    /// Renders a live CRAM / `live_pal` palette viewer (32 subpalettes x 16 colors per page, `Spec 013 RF-11`).
    /// `page`: 0=OBJ(0..31), 1=SC1(32..63), 2=SC2(64..95), 3=SC3(96..127), 4=HOST(224..255).
    static void render_palette_viewer_rgba(
        std::span<const Rgba8, kCps2PaletteColors> live_palette,
        int page,
        int width,
        int height,
        std::vector<u8>& out_rgba,
        bool clear_canvas = true);

    /// Per-pixel priority & OBJ occupancy buffer from the last `render_frame()` call.
    /// Bit 7 (`0x80`) is set on every pixel claimed by an OBJ sprite (fighters, projectiles, combo numbers, native HUD).
    [[nodiscard]] std::span<const u8> prio_buffer() const noexcept { return prio_buf_; }

    /// Resolves an indexed framebuffer + live CPS-2 RGBA8 palette into a P6 PPM image file.
    static bool write_frame_ppm(
        const std::filesystem::path& out_path,
        std::span<const u16> indexed_fb,
        int width,
        int height,
        std::span<const Rgba8, kCps2PaletteColors> live_palette,
        std::string& error_out);

    /// Writes structured JSON frame metadata (frame, layers, PPU regs, active patches, active OBJ sprites)
    /// alongside a PPM capture so the exact scene can be inspected or reproduced in `xmvsf_diff` (`RF-12`).
    static bool write_frame_metadata_json(
        const std::filesystem::path& out_path,
        u64 frame,
        int width,
        int height,
        const MemoryBus& bus,
        PpuLayerMask layers,
        const std::vector<std::string>& active_patches,
        u32 patch_config_hash,
        std::string& error_out);

private:
    PpuLayerMask layer_mask_{};
    std::array<bool, kMaxObjEntries> suppressed_indices_{};
    std::size_t suppressed_count_ = 0u;
    std::vector<u8> prio_buf_;
};

} // namespace xmvsf::hal
