#include "xmvsf/hal/ppu_renderer.hpp"

#include <algorithm>
#include <fstream>

namespace xmvsf::hal {

namespace {

// CPS-2 active native display origin inside the 512x256 raster coordinate space:
// Native 384x224 covers X in [64..447] (center X=256), Y in [16..239] (center Y=128).
constexpr int kNativeCenterX = 256;
constexpr int kNativeOriginY = 16;

// Exact MAME CPS-1/CPS-2 tilemap memory index mappings (64x64 logical tiles)
[[nodiscard]] inline u32 scroll1_tile_index(int col, int row) noexcept {
    return static_cast<u32>((row & 0x1F) + ((col & 0x3F) << 5) + ((row & 0x20) << 6));
}

[[nodiscard]] inline u32 scroll2_tile_index(int col, int row) noexcept {
    return static_cast<u32>((row & 0x0F) + ((col & 0x3F) << 4) + ((row & 0x30) << 6));
}

[[nodiscard]] inline u32 scroll3_tile_index(int col, int row) noexcept {
    return static_cast<u32>((row & 0x07) + ((col & 0x3F) << 3) + ((row & 0x38) << 6));
}

// CPS-2 GFX ROM Bank 1 offset for Scroll 1/2/3 (MAME mapper_cps2_table: 0x20000 * 64 = 0x800000 bytes = 8 MB).
// CPS-2 OBJ Sprites use the full 32 MB region linearly starting at offset 0.
constexpr std::size_t kCps2ScrollGfxBaseBytes = 0x800000u;

/// Fetches a 4-bit pixel (0..15, 15 = transparent) from a decoded CPS-2 8x8 tile (Scroll 1).
[[nodiscard]] inline u8 sample_tile8(
    std::span<const u8> gfx,
    u32 code,
    bool right_half,
    int px,
    int py) noexcept {
    const std::size_t off = kCps2ScrollGfxBaseBytes +
                            static_cast<std::size_t>(code & 0x1FFFFu) * 64u +
                            static_cast<std::size_t>(py) * 8u +
                            (right_half ? 4u : 0u) +
                            static_cast<std::size_t>(px >> 1);
    if (off >= gfx.size()) return 15u;
    const u8 packed = gfx[off];
    return (px & 1) ? static_cast<u8>((packed >> 4) & 0x0Fu) : static_cast<u8>(packed & 0x0Fu);
}

/// Fetches a 4-bit pixel from a decoded CPS-2 16x16 tile (Scroll 2).
[[nodiscard]] inline u8 sample_scroll2_tile16(
    std::span<const u8> gfx,
    u32 code,
    int px,
    int py) noexcept {
    const std::size_t off = kCps2ScrollGfxBaseBytes +
                            static_cast<std::size_t>(code & 0x0FFFFu) * 128u +
                            static_cast<std::size_t>(py) * 8u +
                            static_cast<std::size_t>(px >> 1);
    if (off >= gfx.size()) return 15u;
    const u8 packed = gfx[off];
    return (px & 1) ? static_cast<u8>((packed >> 4) & 0x0Fu) : static_cast<u8>(packed & 0x0Fu);
}

/// Fetches a 4-bit pixel from a decoded CPS-2 16x16 OBJ Sprite tile (linear 0..32 MB).
[[nodiscard]] inline u8 sample_sprite_tile16(
    std::span<const u8> gfx,
    u32 code,
    int px,
    int py) noexcept {
    const std::size_t off = static_cast<std::size_t>(code) * 128u +
                            static_cast<std::size_t>(py) * 8u +
                            static_cast<std::size_t>(px >> 1);
    if (off >= gfx.size()) return 15u;
    const u8 packed = gfx[off];
    return (px & 1) ? static_cast<u8>((packed >> 4) & 0x0Fu) : static_cast<u8>(packed & 0x0Fu);
}

/// Fetches a 4-bit pixel from a decoded CPS-2 32x32 tile (Scroll 3).
[[nodiscard]] inline u8 sample_tile32(
    std::span<const u8> gfx,
    u32 code,
    int px,
    int py) noexcept {
    const std::size_t off = kCps2ScrollGfxBaseBytes +
                            static_cast<std::size_t>(code & 0x03FFFu) * 512u +
                            static_cast<std::size_t>(py) * 16u +
                            static_cast<std::size_t>(px >> 1);
    if (off >= gfx.size()) return 15u;
    const u8 packed = gfx[off];
    return (px & 1) ? static_cast<u8>((packed >> 4) & 0x0Fu) : static_cast<u8>(packed & 0x0Fu);
}

[[nodiscard]] inline u16 read_vram16(std::span<const u8> vram, u32 off) noexcept {
    if (off + 1u >= vram.size()) return 0u;
    return read_be16(vram.data() + off);
}

} // namespace

PpuRenderStats PpuRenderer::render_frame(
    const MemoryBus& bus,
    std::span<const u8> gfx_4bpp,
    int width,
    int height,
    std::vector<u16>& out_indexed_fb,
    std::span<const ObjSuppressRegion> suppress_objs) {
    PpuRenderStats stats{};
    if (width <= 0 || height <= 0) return stats;

    const std::size_t pixel_count = static_cast<std::size_t>(width) * static_cast<std::size_t>(height);
    // Clear to CPS-2 backdrop (transparent/black index 15) and lowest priority (0)
    out_indexed_fb.assign(pixel_count, 0x000Fu);
    prio_buf_.assign(pixel_count, 0u);

    if (gfx_4bpp.empty()) return stats;

    const auto& ppu = bus.ppu();
    const auto vram = bus.vram();

    // CPS-2 origin X expands symmetrically around center X=256 for widescreen!
    // Native 384 -> origin_x = 64; Widescreen 480 -> origin_x = 16.
    const int origin_x = kNativeCenterX - (width / 2);
    const int origin_y = kNativeOriginY;

    auto vram_base_from = [](u16 reg) noexcept -> u32 {
        const u32 off = (static_cast<u32>(reg) << 8) & 0x3FFFFu;
        return (off < 0x30000u) ? off : (off & 0x2FFFFu);
    };

    // Build active raster bands: if the runner recorded mid-frame Level 4 Raster IRQ splits,
    // render each scanline band with its exact CPS-A / CPS-B / OBJ_OUT register snapshot!
    PpuRegisters::RasterSlice fallback_slice{};
    fallback_slice.start_scanline = 0u;
    fallback_slice.cps_a = ppu.cps_a_raw();
    fallback_slice.cps_b = ppu.cps_b_raw();
    fallback_slice.obj_out = ppu.obj_out_raw();

    const std::span<const PpuRegisters::RasterSlice> slices =
        (ppu.raster_slice_count() > 0u)
            ? ppu.raster_slices()
            : std::span<const PpuRegisters::RasterSlice>(&fallback_slice, 1u);

    for (std::size_t s_idx = 0; s_idx < slices.size(); ++s_idx) {
        const auto& sl = slices[s_idx];
        const int band_y0 = (s_idx == 0u)
            ? 0
            : std::clamp<int>(static_cast<int>(sl.start_scanline) - origin_y, 0, height);
        const int band_y1 = (s_idx + 1u < slices.size())
            ? std::clamp<int>(static_cast<int>(slices[s_idx + 1u].start_scanline) - origin_y, 0, height)
            : height;
        if (band_y0 >= band_y1) continue;

        const u16 layer_ctrl = sl.cps_b[0x26 / 2];
        const u16 vid_ctrl = sl.cps_a[0x22 / 2];

        // Layer enable bits (CPS-B-21: Scroll1=0x02, Scroll2=0x04, Scroll3=0x08) gated by output-only layer_mask_ (RF-09)
        const bool en_sc1 = layer_mask_.scroll1 && ((layer_ctrl == 0u) || ((layer_ctrl & 0x0002u) != 0));
        const bool en_sc2 = layer_mask_.scroll2 && ((layer_ctrl == 0u) || ((layer_ctrl & 0x0004u) != 0));
        const bool en_sc3 = layer_mask_.scroll3 && ((layer_ctrl == 0u) || ((layer_ctrl & 0x0008u) != 0));

        // CPS-2 3-bit priority levels for Scroll 1/2/3 from CPS-2 Object Output reg 0x400004
        const u16 prio_ctrl = sl.obj_out[0x04 / 2];
        const u8 sc_prio[4] = {
            0u,
            static_cast<u8>((prio_ctrl >> 4) & 7u),
            static_cast<u8>((prio_ctrl >> 8) & 7u),
            static_cast<u8>((prio_ctrl >> 12) & 7u),
        };

        // CPS-B priority group masks (high-priority foreground pens boost pixel priority by +1)
        u16 hi_mask[4]{};
        for (int g = 0; g < 4; ++g) {
            hi_mask[g] = sl.cps_b[static_cast<std::size_t>((0x28 + (g & 3) * 2) / 2)];
        }

        auto render_scroll1 = [&](u8 layer_prio) {
            if (!en_sc1) return;
            const u32 base = vram_base_from(sl.cps_a[0x02 / 2]);
            const int sx_reg = static_cast<int>(sl.cps_a[0x0C / 2]);
            const int sy_reg = static_cast<int>(sl.cps_a[0x0E / 2]);

            for (int y = band_y0; y < band_y1; ++y) {
                const int wy = (y + origin_y + sy_reg) & 0x1FF;
                const int tile_row = wy >> 3;
                const int in_y = wy & 7;
                const std::size_t row_dst = static_cast<std::size_t>(y) * static_cast<std::size_t>(width);

                for (int x = 0; x < width; ++x) {
                    const int wx = (x + origin_x + sx_reg) & 0x1FF;
                    const int tile_col = wx >> 3;
                    const int in_x = wx & 7;

                    const u32 tidx = scroll1_tile_index(tile_col, tile_row);
                    const u32 entry_off = base + tidx * 4u;
                    const u16 code = read_vram16(vram, entry_off);
                    const u16 attr = read_vram16(vram, entry_off + 2u);

                    const bool flip_x = (attr & 0x0020u) != 0;
                    const bool flip_y = (attr & 0x0040u) != 0;
                    const int px = flip_x ? (7 - in_x) : in_x;
                    const int py = flip_y ? (7 - in_y) : in_y;
                    const bool right_half = ((tidx >> 5) & 1u) != 0;

                    const u8 color_idx = sample_tile8(gfx_4bpp, code, right_half, px, py);
                    if (color_idx == 15u) continue;

                    const u8 pal = static_cast<u8>((attr & 0x001Fu) + 0x20u); // Page 1
                    const u8 group = static_cast<u8>((attr >> 7) & 3u);
                    const bool is_hi = ((hi_mask[group] >> color_idx) & 1u) != 0;
                    const u8 pval = static_cast<u8>(std::min<int>(7, layer_prio + (is_hi ? 1 : 0)));

                    out_indexed_fb[row_dst + static_cast<std::size_t>(x)] =
                        static_cast<u16>((static_cast<u16>(pal) << 8) | color_idx);
                    prio_buf_[row_dst + static_cast<std::size_t>(x)] = static_cast<u8>(0x40u | pval);
                    stats.scroll1_pixels++;
                }
            }
        };

        auto render_scroll2 = [&](u8 layer_prio) {
            if (!en_sc2) return;
            const u32 base = vram_base_from(sl.cps_a[0x04 / 2]);
            const int sx_base = static_cast<int>(sl.cps_a[0x10 / 2]);
            const int sy_reg = static_cast<int>(sl.cps_a[0x12 / 2]);
            const bool rowscroll_en = (vid_ctrl & 0x0001u) != 0;
            const u32 rs_base = vram_base_from(sl.cps_a[0x08 / 2]);
            const int rs_start = static_cast<int>(sl.cps_a[0x20 / 2]);

            for (int y = band_y0; y < band_y1; ++y) {
                const int screen_y = y + origin_y;
                int sx_line = sx_base;
                if (rowscroll_en) {
                    const u32 rs_idx = static_cast<u32>((screen_y + rs_start) & 0x3FF);
                    sx_line += static_cast<i16>(read_vram16(vram, rs_base + rs_idx * 2u));
                }

                const int wy = (screen_y + sy_reg) & 0x3FF;
                const int tile_row = wy >> 4;
                const int in_y = wy & 15;
                const std::size_t row_dst = static_cast<std::size_t>(y) * static_cast<std::size_t>(width);

                for (int x = 0; x < width; ++x) {
                    const int wx = (x + origin_x + sx_line) & 0x3FF;
                    const int tile_col = wx >> 4;
                    const int in_x = wx & 15;

                    const u32 tidx = scroll2_tile_index(tile_col, tile_row);
                    const u32 entry_off = base + tidx * 4u;
                    const u16 code = read_vram16(vram, entry_off);
                    const u16 attr = read_vram16(vram, entry_off + 2u);

                    const bool flip_x = (attr & 0x0020u) != 0;
                    const bool flip_y = (attr & 0x0040u) != 0;
                    const int px = flip_x ? (15 - in_x) : in_x;
                    const int py = flip_y ? (15 - in_y) : in_y;

                    const u8 color_idx = sample_scroll2_tile16(gfx_4bpp, code, px, py);
                    if (color_idx == 15u) continue;

                    const u8 pal = static_cast<u8>((attr & 0x001Fu) + 0x40u); // Page 2
                    const u8 group = static_cast<u8>((attr >> 7) & 3u);
                    const bool is_hi = ((hi_mask[group] >> color_idx) & 1u) != 0;
                    const u8 pval = static_cast<u8>(std::min<int>(7, layer_prio + (is_hi ? 1 : 0)));

                    out_indexed_fb[row_dst + static_cast<std::size_t>(x)] =
                        static_cast<u16>((static_cast<u16>(pal) << 8) | color_idx);
                    prio_buf_[row_dst + static_cast<std::size_t>(x)] = static_cast<u8>(0x40u | pval);
                    stats.scroll2_pixels++;
                }
            }
        };

        auto render_scroll3 = [&](u8 layer_prio) {
            if (!en_sc3) return;
            const u32 base = vram_base_from(sl.cps_a[0x06 / 2]);
            const int sx_reg = static_cast<int>(sl.cps_a[0x14 / 2]);
            const int sy_reg = static_cast<int>(sl.cps_a[0x16 / 2]);

            for (int y = band_y0; y < band_y1; ++y) {
                const int wy = (y + origin_y + sy_reg) & 0x7FF;
                const int tile_row = wy >> 5;
                const int in_y = wy & 31;
                const std::size_t row_dst = static_cast<std::size_t>(y) * static_cast<std::size_t>(width);

                for (int x = 0; x < width; ++x) {
                    const int wx = (x + origin_x + sx_reg) & 0x7FF;
                    const int tile_col = wx >> 5;
                    const int in_x = wx & 31;

                    const u32 tidx = scroll3_tile_index(tile_col, tile_row);
                    const u32 entry_off = base + tidx * 4u;
                    const u16 code = read_vram16(vram, entry_off) & 0x3FFFu;
                    const u16 attr = read_vram16(vram, entry_off + 2u);

                    const bool flip_x = (attr & 0x0020u) != 0;
                    const bool flip_y = (attr & 0x0040u) != 0;
                    const int px = flip_x ? (31 - in_x) : in_x;
                    const int py = flip_y ? (31 - in_y) : in_y;

                    const u8 color_idx = sample_tile32(gfx_4bpp, code, px, py);
                    if (color_idx == 15u) continue;

                    const u8 pal = static_cast<u8>((attr & 0x001Fu) + 0x60u); // Page 3
                    const u8 group = static_cast<u8>((attr >> 7) & 3u);
                    const bool is_hi = ((hi_mask[group] >> color_idx) & 1u) != 0;
                    const u8 pval = static_cast<u8>(std::min<int>(7, layer_prio + (is_hi ? 1 : 0)));

                    out_indexed_fb[row_dst + static_cast<std::size_t>(x)] =
                        static_cast<u16>((static_cast<u16>(pal) << 8) | color_idx);
                    prio_buf_[row_dst + static_cast<std::size_t>(x)] = static_cast<u8>(0x40u | pval);
                    stats.scroll3_pixels++;
                }
            }
        };

        // Draw background tilemaps in hardware layer_control order (l0 -> l1 -> l2 -> l3)
        const int order[4] = {
            static_cast<int>((layer_ctrl >> 6) & 3u),
            static_cast<int>((layer_ctrl >> 8) & 3u),
            static_cast<int>((layer_ctrl >> 10) & 3u),
            static_cast<int>((layer_ctrl >> 12) & 3u),
        };
        bool drawn_layer[4] = {false, false, false, false};

        for (int slot = 0; slot < 4; ++slot) {
            const int lid = order[slot];
            if (lid >= 1 && lid <= 3 && !drawn_layer[lid]) {
                drawn_layer[lid] = true;
                if (lid == 1) render_scroll1(sc_prio[1]);
                else if (lid == 2) render_scroll2(sc_prio[2]);
                else if (lid == 3) render_scroll3(sc_prio[3]);
            }
        }
    }

    // In Widescreen (> 384px), when the camera reaches the far left/right corner of a stage,
    // Capcom's Scroll 2/3 tilemaps can stop 16px short of the extended edge, leaving an empty
    // backdrop strip (0x000F). Seamlessly extend the nearest valid stage-edge pixel across any
    // empty outer margin strip (before OBJ sprites draw on top!).
    if (width > kCps2NativeWidth) {
        const int margin = (width - kCps2NativeWidth) / 2;
        for (int y = 0; y < height; ++y) {
            const std::size_t row = static_cast<std::size_t>(y) * static_cast<std::size_t>(width);
            // Left outer margin: find first valid non-backdrop pixel up to margin + 16
            if (out_indexed_fb[row] == 0x000Fu) {
                int first_valid = -1;
                const int scan_l = std::min(width, margin + 16);
                for (int x = 1; x < scan_l; ++x) {
                    if (out_indexed_fb[row + static_cast<std::size_t>(x)] != 0x000Fu) {
                        first_valid = x;
                        break;
                    }
                }
                if (first_valid > 0) {
                    const u16 edge_px = out_indexed_fb[row + static_cast<std::size_t>(first_valid)];
                    const u8  edge_pr = prio_buf_[row + static_cast<std::size_t>(first_valid)];
                    for (int x = 0; x < first_valid; ++x) {
                        out_indexed_fb[row + static_cast<std::size_t>(x)] = edge_px;
                        prio_buf_[row + static_cast<std::size_t>(x)] = edge_pr;
                    }
                }
            }
            // Right outer margin: find last valid non-backdrop pixel down to width - margin - 16
            if (out_indexed_fb[row + static_cast<std::size_t>(width - 1)] == 0x000Fu) {
                int last_valid = -1;
                const int scan_r = std::max(0, width - margin - 16);
                for (int x = width - 2; x >= scan_r; --x) {
                    if (out_indexed_fb[row + static_cast<std::size_t>(x)] != 0x000Fu) {
                        last_valid = x;
                        break;
                    }
                }
                if (last_valid >= 0 && last_valid < width - 1) {
                    const u16 edge_px = out_indexed_fb[row + static_cast<std::size_t>(last_valid)];
                    const u8  edge_pr = prio_buf_[row + static_cast<std::size_t>(last_valid)];
                    for (int x = last_valid + 1; x < width; ++x) {
                        out_indexed_fb[row + static_cast<std::size_t>(x)] = edge_px;
                        prio_buf_[row + static_cast<std::size_t>(x)] = edge_pr;
                    }
                }
            }
        }
    }

    // Output-only OBJ toggle (RF-09): skip sprite drawing without touching OBJ RAM
    if (!layer_mask_.obj) {
        return stats;
    }

    // Draw CPS-2 OBJ Sprites from active Object RAM bank (8-byte entries, terminated by 0x8000 sentinel)
    // Exact CPS-2 Object Output coordinate mapping into the 512x256 raster space:
    //   xoffs = 64 - CPS2_OBJ_XOFFS, yoffs = 16 - CPS2_OBJ_YOFFS
    //   Sprites with attr bit 7 (0x80) set cancel the global OBJ scroll offset (screen-fixed).
    //   Viewport origin (origin_x = 256 - width/2, origin_y = 16) maps 512x256 -> [0..width-1, 0..height-1].
    const auto obj = bus.active_obj_ram();
    const int obj_xoffs_reg = static_cast<int>(ppu.obj_x_offset() & 0x3FFu);
    const int obj_yoffs_reg = static_cast<int>(ppu.obj_y_offset() & 0x3FFu);
    const int xoffs = 64 - obj_xoffs_reg;
    const int yoffs = 16 - obj_yoffs_reg;

    // Find end of sprite list (CPS-2 hardware stops at yw >= 0x8000 or aw >= 0xFF00)
    std::size_t last_entry = 0;
    const std::size_t max_entries = obj.size() / 8u;
    for (std::size_t i = 0; i < max_entries; ++i) {
        const u16 yw = read_be16(obj.data() + i * 8u + 2u);
        const u16 aw = read_be16(obj.data() + i * 8u + 6u);
        if (yw >= 0x8000u || aw >= 0xFF00u) {
            break;
        }
        last_entry = i + 1u;
    }

    // Exact CPS-2 hardware OBJ linebuffer semantics (equivalent to MAME cps2_render_sprites):
    // Later sprites in OBJ RAM (higher idx) always win sprite-vs-sprite overlap regardless of
    // spr_prio; the winning sprite pixel is then compared against background Scroll priority.
    // Iterating reverse (last_entry - 1 -> 0) with bit 7 (0x80) as the "sprite claimed" flag
    // implements this in a single pass with zero extra framebuffer allocation.
    for (std::size_t rev = last_entry; rev > 0; --rev) {
        const std::size_t idx = rev - 1u;
        if (suppressed_count_ > 0u && idx < suppressed_indices_.size() && suppressed_indices_[idx]) {
            continue; // Output-only index suppression (RF-08)
        }
        const std::size_t off = idx * 8u;
        const u16 xw = read_be16(obj.data() + off + 0u);
        const u16 yw = read_be16(obj.data() + off + 2u);
        const u16 cw = read_be16(obj.data() + off + 4u);
        const u16 aw = read_be16(obj.data() + off + 6u);

        if (xw == 0u && yw == 0u && cw == 0u && aw == 0u) continue;

        const u8 spr_prio = static_cast<u8>((xw >> 13) & 7u);
        const u32 code = static_cast<u32>(cw) | ((static_cast<u32>(yw) & 0x6000u) << 3);
        const u8 pal = static_cast<u8>(aw & 0x001Fu); // Page 0 (0..31)
        const bool flip_x = (aw & 0x0020u) != 0;
        const bool flip_y = (aw & 0x0040u) != 0;
        const bool fixed_pos = (aw & 0x0080u) != 0;
        const int nx = static_cast<int>((aw >> 8) & 0x0Fu) + 1;
        const int ny = static_cast<int>((aw >> 12) & 0x0Fu) + 1;

        int base_x = static_cast<int>(xw & 0x3FFu);
        int base_y = static_cast<int>(yw & 0x3FFu);
        if (fixed_pos) {
            base_x += obj_xoffs_reg;
            base_y += obj_yoffs_reg;
        }
        base_x = (base_x + xoffs) & 0x3FF;
        base_y = (base_y + yoffs) & 0x3FF;
        if (base_x >= 0x300) base_x -= 0x400;
        if (base_y >= 0x300) base_y -= 0x400;

        const int screen_x = base_x - origin_x;
        const int screen_y = base_y - origin_y;

        // Whole-sprite screen-bounds early-out (avoids looping over off-screen 16x128 tiles
        // during 1,024-sprite OBJ RAM spikes while remaining 100% bit-exact).
        if (screen_x >= width || screen_x + nx * 16 <= 0 ||
            screen_y >= height || screen_y + ny * 16 <= 0) {
            continue;
        }

        if (!suppress_objs.empty()) {
            bool suppressed = false;
            for (const auto& r : suppress_objs) {
                const bool pal_match = (r.pal == 0xFFu) ||
                                       (r.pal == 0xFEu && (pal == 3u || pal == 26u)) ||
                                       (r.pal == 0xFDu && (pal == 1u || (pal >= 4u && pal <= 21u))) ||
                                       (pal == r.pal);
                if (pal_match &&
                    screen_x >= r.x0 && screen_x < r.x1 &&
                    screen_y >= r.y0 && screen_y < r.y1) {
                    suppressed = true;
                    break;
                }
            }
            if (suppressed) continue;
        }

        const std::size_t gfx_size = gfx_4bpp.size();
        const u8* gfx_ptr = gfx_4bpp.data();
        const u16 pal_hi = static_cast<u16>(static_cast<u16>(pal) << 8);
        bool drew_any = false;
        for (int ty = 0; ty < ny; ++ty) {
            const int sy = screen_y + ty * 16;
            if (sy >= height || sy + 16 <= 0) continue;

            const int tile_row_idx = flip_y ? (ny - 1 - ty) : ty;
            const int py_start = std::max(0, -sy);
            const int py_end   = std::min(16, height - sy);

            for (int tx = 0; tx < nx; ++tx) {
                const int sx = screen_x + tx * 16;
                if (sx >= width || sx + 16 <= 0) continue;

                const int tile_col_idx = flip_x ? (nx - 1 - tx) : tx;
                // Exact CPS-2 multi-tile sprite code progression: wraps within 16-tile row, +0x10 per row
                const u32 tile_code = (code & ~0x0Fu) + ((code + static_cast<u32>(tile_col_idx)) & 0x0Fu) +
                                      static_cast<u32>(tile_row_idx) * 0x10u;
                const std::size_t tile_base = static_cast<std::size_t>(tile_code) * 128u;
                if (tile_base + 128u > gfx_size) continue;

                const int px_start = std::max(0, -sx);
                const int px_end   = std::min(16, width - sx);

                for (int py = py_start; py < py_end; ++py) {
                    const int dy = sy + py;
                    const int src_y = flip_y ? (15 - py) : py;
                    const std::size_t row_dst = static_cast<std::size_t>(dy) * static_cast<std::size_t>(width);
                    const u8* tile_row = gfx_ptr + tile_base + static_cast<std::size_t>(src_y) * 8u;

                    for (int px = px_start; px < px_end; ++px) {
                        const int dx = sx + px;
                        const std::size_t pidx = row_dst + static_cast<std::size_t>(dx);
                        const u8 cell = prio_buf_[pidx];
                        if ((cell & 0x80u) != 0) continue; // Already claimed by a later (higher-idx) sprite

                        const int src_x = flip_x ? (15 - px) : px;
                        const u8 byte = tile_row[static_cast<std::size_t>(src_x >> 1)];
                        const u8 color_idx = ((src_x & 1) != 0)
                            ? static_cast<u8>((byte >> 4) & 0x0Fu)
                            : static_cast<u8>(byte & 0x0Fu);
                        if (color_idx == 15u) continue;

                        prio_buf_[pidx] = static_cast<u8>(cell | 0x80u);
                        // Exact CPS-2 hardware priority (MAME cps1.cpp):
                        // At each priority level p (0..7), OBJ(p) is rendered before Scroll(p), so
                        // Scroll(p) occludes OBJ(p). Bit 6 (0x40) marks a drawn Scroll pixel;
                        // backdrop pixels (0x00) always allow any OBJ (including spr_prio == 0).
                        const bool behind_scroll = ((cell & 0x40u) != 0) && (spr_prio <= (cell & 0x07u));
                        if (!behind_scroll) {
                            out_indexed_fb[pidx] = static_cast<u16>(pal_hi | color_idx);
                            stats.sprite_pixels++;
                            drew_any = true;
                        }
                    }
                }
            }
        }
        if (drew_any) stats.sprites_drawn++;
    }

    return stats;
}

bool PpuRenderer::write_frame_ppm(
    const std::filesystem::path& out_path,
    std::span<const u16> indexed_fb,
    int width,
    int height,
    std::span<const Rgba8, kCps2PaletteColors> live_palette,
    std::string& error_out) {
    if (width <= 0 || height <= 0 ||
        indexed_fb.size() < static_cast<std::size_t>(width) * static_cast<std::size_t>(height)) {
        error_out = "invalid framebuffer dimensions for PPM export";
        return false;
    }

    if (out_path.has_parent_path()) {
        std::error_code ec;
        std::filesystem::create_directories(out_path.parent_path(), ec);
    }

    std::ofstream ofs(out_path, std::ios::binary);
    if (!ofs) {
        error_out = "cannot open PPM output: " + out_path.string();
        return false;
    }

    std::vector<u8> rgb(static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 3u);
    for (std::size_t i = 0; i < static_cast<std::size_t>(width) * static_cast<std::size_t>(height); ++i) {
        const u16 packed = indexed_fb[i];
        const u8 color_idx = static_cast<u8>(packed & 0x0Fu);
        const u8 pal_idx = static_cast<u8>((packed >> 8) & 0xFFu);
        if (color_idx == 15u) {
            rgb[i * 3u + 0u] = 0;
            rgb[i * 3u + 1u] = 0;
            rgb[i * 3u + 2u] = 0;
        } else {
            const auto& c = live_palette[static_cast<std::size_t>(pal_idx) * 16u + color_idx];
            rgb[i * 3u + 0u] = c.r;
            rgb[i * 3u + 1u] = c.g;
            rgb[i * 3u + 2u] = c.b;
        }
    }

    ofs << "P6\n" << width << " " << height << "\n255\n";
    ofs.write(reinterpret_cast<const char*>(rgb.data()), static_cast<std::streamsize>(rgb.size()));
    if (!ofs) {
        error_out = "failed writing PPM pixels: " + out_path.string();
        return false;
    }
    return true;
}

bool PpuRenderer::write_frame_metadata_json(
    const std::filesystem::path& out_path,
    u64 frame,
    int width,
    int height,
    const MemoryBus& bus,
    PpuLayerMask layers,
    const std::vector<std::string>& active_patches,
    u32 patch_config_hash,
    std::string& error_out) {
    std::error_code ec;
    if (out_path.has_parent_path()) {
        std::filesystem::create_directories(out_path.parent_path(), ec);
    }
    std::ofstream ofs(out_path, std::ios::trunc);
    if (!ofs.is_open()) {
        error_out = "failed to open JSON metadata output: " + out_path.string();
        return false;
    }

    auto escape_json = [](const std::string& s) -> std::string {
        std::string out;
        out.reserve(s.size());
        for (char ch : s) {
            if (ch == '"' || ch == '\\') out.push_back('\\');
            out.push_back(ch);
        }
        return out;
    };

    const auto& ppu = bus.ppu();
    const u16 game_mode   = bus.read16(0x00FF5104u);
    const u8  round_state = bus.read8(0x00FF5000u);
    const int origin_x = 256 - (width / 2);
    const int origin_y = 16;
    const int obj_xoffs_reg = static_cast<int>(ppu.obj_x_offset() & 0x3FFu);
    const int obj_yoffs_reg = static_cast<int>(ppu.obj_y_offset() & 0x3FFu);
    const int xoffs = 64 - obj_xoffs_reg;
    const int yoffs = 16 - obj_yoffs_reg;

    const auto& cps_a = ppu.cps_a_raw();
    const auto& cps_b = ppu.cps_b_raw();
    const auto& obj_out = ppu.obj_out_raw();
    const u16 prio_ctrl = obj_out[0x04 / 2];
    const u8 sc1_prio = static_cast<u8>((prio_ctrl >> 4) & 7u);
    const u8 sc2_prio = static_cast<u8>((prio_ctrl >> 8) & 7u);
    const u8 sc3_prio = static_cast<u8>((prio_ctrl >> 12) & 7u);
    const u16 hi0 = cps_b[0x28 / 2];
    const u16 hi1 = cps_b[0x2A / 2];
    const u16 hi2 = cps_b[0x2C / 2];
    const u16 hi3 = cps_b[0x2E / 2];
    const u16 vid_ctrl = cps_a[0x22 / 2];

    ofs << "{\n"
        << "  \"frame\": " << static_cast<unsigned long long>(frame) << ",\n"
        << "  \"width\": " << width << ",\n"
        << "  \"height\": " << height << ",\n"
        << "  \"game_mode\": " << game_mode << ",\n"
        << "  \"round_state\": " << static_cast<unsigned int>(round_state) << ",\n"
        << "  \"layers\": {\n"
        << "    \"scroll1\": " << (layers.scroll1 ? "true" : "false") << ",\n"
        << "    \"scroll2\": " << (layers.scroll2 ? "true" : "false") << ",\n"
        << "    \"scroll3\": " << (layers.scroll3 ? "true" : "false") << ",\n"
        << "    \"obj\": "     << (layers.obj     ? "true" : "false") << "\n"
        << "  },\n"
        << "  \"ppu_regs\": {\n"
        << "    \"layer_control\": " << ppu.layer_control() << ",\n"
        << "    \"vid_ctrl\": " << vid_ctrl << ",\n"
        << "    \"prio_ctrl\": " << prio_ctrl << ",\n"
        << "    \"scroll_prios\": [" << static_cast<unsigned int>(sc1_prio)
        << ", " << static_cast<unsigned int>(sc2_prio)
        << ", " << static_cast<unsigned int>(sc3_prio) << "],\n"
        << "    \"hi_mask\": [" << hi0 << ", " << hi1 << ", " << hi2 << ", " << hi3 << "],\n"
        << "    \"scroll1_x\": " << ppu.scroll1_x() << ",\n"
        << "    \"scroll1_y\": " << ppu.scroll1_y() << ",\n"
        << "    \"scroll2_x\": " << ppu.scroll2_x() << ",\n"
        << "    \"scroll2_y\": " << ppu.scroll2_y() << ",\n"
        << "    \"scroll3_x\": " << ppu.scroll3_x() << ",\n"
        << "    \"scroll3_y\": " << ppu.scroll3_y() << ",\n"
        << "    \"obj_x_offset\": " << obj_xoffs_reg << ",\n"
        << "    \"obj_y_offset\": " << obj_yoffs_reg << ",\n"
        << "    \"raster_slice_count\": " << ppu.raster_slice_count() << "\n"
        << "  },\n";
    if (ppu.raster_slice_count() > 0u) {
        ofs << "  \"raster_slices\": [\n";
        const auto slices = ppu.raster_slices();
        for (std::size_t s = 0u; s < slices.size(); ++s) {
            const auto& sl = slices[s];
            const u16 s_prio = sl.obj_out[0x04 / 2];
            if (s > 0u) ofs << ",\n";
            ofs << "    {\"line\": " << sl.start_scanline
                << ", \"layer_ctrl\": " << sl.cps_b[0x26 / 2]
                << ", \"prio_ctrl\": " << s_prio
                << ", \"hi_mask\": [" << sl.cps_b[0x28 / 2] << ", " << sl.cps_b[0x2A / 2]
                << ", " << sl.cps_b[0x2C / 2] << ", " << sl.cps_b[0x2E / 2] << "]}";
        }
        ofs << "\n  ],\n";
    }
    ofs << "  \"patch_config_hash\": " << patch_config_hash << ",\n"
        << "  \"active_patches\": [";
    for (std::size_t i = 0u; i < active_patches.size(); ++i) {
        if (i > 0u) ofs << ", ";
        ofs << "\"" << escape_json(active_patches[i]) << "\"";
    }
    ofs << "],\n"
        << "  \"sprites\": [\n";

    const auto obj = bus.active_obj_ram();
    const std::size_t max_entries = obj.size() / 8u;
    bool first_spr = true;
    for (std::size_t i = 0u; i < max_entries; ++i) {
        const u16 xw = read_be16(obj.data() + i * 8u + 0u);
        const u16 yw = read_be16(obj.data() + i * 8u + 2u);
        const u16 cw = read_be16(obj.data() + i * 8u + 4u);
        const u16 aw = read_be16(obj.data() + i * 8u + 6u);
        if (yw >= 0x8000u || aw >= 0xFF00u) break;
        if (xw == 0u && yw == 0u && cw == 0u && aw == 0u) continue;

        const u8 spr_prio = static_cast<u8>((xw >> 13) & 7u);
        const u32 code = static_cast<u32>(cw) | ((static_cast<u32>(yw) & 0x6000u) << 3);
        const u8 pal = static_cast<u8>(aw & 0x001Fu);
        const bool flip_x = (aw & 0x0020u) != 0;
        const bool flip_y = (aw & 0x0040u) != 0;
        const bool fixed_pos = (aw & 0x0080u) != 0;
        const int nx = static_cast<int>((aw >> 8) & 0x0Fu) + 1;
        const int ny = static_cast<int>((aw >> 12) & 0x0Fu) + 1;

        int base_x = static_cast<int>(xw & 0x3FFu);
        int base_y = static_cast<int>(yw & 0x3FFu);
        if (fixed_pos) {
            base_x += obj_xoffs_reg;
            base_y += obj_yoffs_reg;
        }
        base_x = (base_x + xoffs) & 0x3FF;
        base_y = (base_y + yoffs) & 0x3FF;
        if (base_x >= 0x300) base_x -= 0x400;
        if (base_y >= 0x300) base_y -= 0x400;

        if (!first_spr) ofs << ",\n";
        first_spr = false;
        ofs << "    {\"index\": " << i
            << ", \"x\": " << (base_x - origin_x)
            << ", \"y\": " << (base_y - origin_y)
            << ", \"w\": " << (nx * 16)
            << ", \"h\": " << (ny * 16)
            << ", \"code\": " << code
            << ", \"pal\": " << static_cast<unsigned int>(pal)
            << ", \"prio\": " << static_cast<unsigned int>(spr_prio)
            << ", \"flip_x\": " << (flip_x ? "true" : "false")
            << ", \"flip_y\": " << (flip_y ? "true" : "false")
            << "}";
    }
    ofs << "\n  ]\n}\n";
    if (!ofs) {
        error_out = "failed writing JSON metadata: " + out_path.string();
        return false;
    }
    return true;
}

void PpuRenderer::set_sprite_suppressed(std::size_t index, bool suppressed) noexcept {
    if (index >= kMaxObjEntries) return;
    if (suppressed_indices_[index] == suppressed) return;
    suppressed_indices_[index] = suppressed;
    if (suppressed) ++suppressed_count_;
    else if (suppressed_count_ > 0u) --suppressed_count_;
}

bool PpuRenderer::is_sprite_suppressed(std::size_t index) const noexcept {
    return (index < kMaxObjEntries) && suppressed_indices_[index];
}

void PpuRenderer::clear_suppressed_sprites() noexcept {
    suppressed_indices_.fill(false);
    suppressed_count_ = 0u;
}

std::vector<ObjSpriteInfo> PpuRenderer::inspect_active_sprites(
    const MemoryBus& bus,
    int width,
    int height) const {
    std::vector<ObjSpriteInfo> out;
    if (width <= 0 || height <= 0) return out;

    const auto& ppu = bus.ppu();
    const auto obj = bus.active_obj_ram();
    const int origin_x = 256 - (width / 2);
    const int origin_y = 16;
    const int obj_xoffs_reg = static_cast<int>(ppu.obj_x_offset() & 0x3FFu);
    const int obj_yoffs_reg = static_cast<int>(ppu.obj_y_offset() & 0x3FFu);
    const int xoffs = 64 - obj_xoffs_reg;
    const int yoffs = 16 - obj_yoffs_reg;

    const std::size_t max_entries = std::min<std::size_t>(obj.size() / 8u, kMaxObjEntries);
    out.reserve(64u);
    for (std::size_t i = 0u; i < max_entries; ++i) {
        const u16 xw = read_be16(obj.data() + i * 8u + 0u);
        const u16 yw = read_be16(obj.data() + i * 8u + 2u);
        const u16 cw = read_be16(obj.data() + i * 8u + 4u);
        const u16 aw = read_be16(obj.data() + i * 8u + 6u);
        if (yw >= 0x8000u || aw >= 0xFF00u) break;
        if (xw == 0u && yw == 0u && cw == 0u && aw == 0u) continue;

        ObjSpriteInfo info{};
        info.index = static_cast<u16>(i);
        info.prio  = static_cast<u8>((xw >> 13) & 7u);
        info.code  = static_cast<u32>(cw) | ((static_cast<u32>(yw) & 0x6000u) << 3);
        info.pal   = static_cast<u8>(aw & 0x001Fu);
        info.flip_x = (aw & 0x0020u) != 0;
        info.flip_y = (aw & 0x0040u) != 0;
        info.fixed_pos = (aw & 0x0080u) != 0;
        const int nx = static_cast<int>((aw >> 8) & 0x0Fu) + 1;
        const int ny = static_cast<int>((aw >> 12) & 0x0Fu) + 1;
        info.width  = nx * 16;
        info.height = ny * 16;

        int base_x = static_cast<int>(xw & 0x3FFu);
        int base_y = static_cast<int>(yw & 0x3FFu);
        if (info.fixed_pos) {
            base_x += obj_xoffs_reg;
            base_y += obj_yoffs_reg;
        }
        base_x = (base_x + xoffs) & 0x3FF;
        base_y = (base_y + yoffs) & 0x3FF;
        if (base_x >= 0x300) base_x -= 0x400;
        if (base_y >= 0x300) base_y -= 0x400;
        info.screen_x = base_x - origin_x;
        info.screen_y = base_y - origin_y;
        info.suppressed = is_sprite_suppressed(i);
        out.push_back(info);
    }
    return out;
}

void PpuRenderer::render_sprite_inspector_rgba(
    const MemoryBus& bus,
    int width,
    int height,
    std::vector<u8>& out_rgba,
    bool clear_canvas,
    int highlight_index) const {
    if (width <= 0 || height <= 0) return;
    const std::size_t needed = static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4u;
    if (clear_canvas || out_rgba.size() != needed) {
        out_rgba.assign(needed, 0u);
    }

    auto put_px = [&](int x, int y, u8 r, u8 g, u8 b, u8 a) noexcept {
        if (x < 0 || x >= width || y < 0 || y >= height) return;
        const std::size_t off = (static_cast<std::size_t>(y) * static_cast<std::size_t>(width) + static_cast<std::size_t>(x)) * 4u;
        out_rgba[off + 0u] = r;
        out_rgba[off + 1u] = g;
        out_rgba[off + 2u] = b;
        out_rgba[off + 3u] = a;
    };

    static constexpr auto glyph3x5 = [](char ch) noexcept -> std::array<u8, 5> {
        switch (ch) {
            case '0': return {0x7, 0x5, 0x5, 0x5, 0x7};
            case '1': return {0x2, 0x6, 0x2, 0x2, 0x7};
            case '2': return {0x7, 0x1, 0x7, 0x4, 0x7};
            case '3': return {0x7, 0x1, 0x7, 0x1, 0x7};
            case '4': return {0x5, 0x5, 0x7, 0x1, 0x1};
            case '5': return {0x7, 0x4, 0x7, 0x1, 0x7};
            case '6': return {0x7, 0x4, 0x7, 0x5, 0x7};
            case '7': return {0x7, 0x1, 0x1, 0x1, 0x1};
            case '8': return {0x7, 0x5, 0x7, 0x5, 0x7};
            case '9': return {0x7, 0x5, 0x7, 0x1, 0x7};
            case 'O': return {0x7, 0x5, 0x5, 0x5, 0x7};
            case 'B': return {0x6, 0x5, 0x6, 0x5, 0x6};
            case 'J': return {0x1, 0x1, 0x1, 0x5, 0x7};
            case 'S': return {0x7, 0x4, 0x7, 0x1, 0x7};
            case 'U': return {0x5, 0x5, 0x5, 0x5, 0x7};
            case 'P': return {0x7, 0x5, 0x7, 0x4, 0x4};
            case ':': return {0x0, 0x2, 0x0, 0x2, 0x0};
            case '#': return {0x5, 0x7, 0x5, 0x7, 0x5};
            case ' ': return {0x0, 0x0, 0x0, 0x0, 0x0};
            default:  return {0x0, 0x0, 0x0, 0x0, 0x0};
        }
    };

    auto draw_str3x5 = [&](int x0, int y0, const std::string& txt, u8 r, u8 g, u8 b) noexcept {
        int cx = x0;
        for (char ch : txt) {
            const auto rows = glyph3x5(ch);
            for (int ry = 0; ry < 5; ++ry) {
                for (int rx = 0; rx < 3; ++rx) {
                    if ((rows[static_cast<std::size_t>(ry)] & (0x4u >> rx)) != 0u) {
                        put_px(cx + rx + 1, y0 + ry + 1, 0u, 0u, 0u, 220u);
                        put_px(cx + rx,     y0 + ry,     r,  g,  b,  255u);
                    }
                }
            }
            cx += 4;
        }
    };

    const auto sprites = inspect_active_sprites(bus, width, height);
    for (const auto& sp : sprites) {
        if (sp.screen_x >= width || sp.screen_x + sp.width <= 0 ||
            sp.screen_y >= height || sp.screen_y + sp.height <= 0) {
            continue;
        }
        const bool is_hl = (highlight_index >= 0 && static_cast<int>(sp.index) == highlight_index);
        u8 r = 64u, g = 232u, b = 255u, a = 210u;
        if (is_hl) {
            r = 255u; g = 232u; b = 48u; a = 255u;
        } else if (sp.suppressed) {
            r = 255u; g = 64u; b = 64u; a = 220u;
        } else {
            // Color-code by priority tier for instant visual separation
            static constexpr std::array<std::array<u8, 3>, 4> kPrioCols = {{
                {80u, 224u, 255u},
                {96u, 255u, 144u},
                {255u, 176u, 64u},
                {232u, 112u, 255u}
            }};
            const auto& c = kPrioCols[sp.prio & 3u];
            r = c[0]; g = c[1]; b = c[2];
        }

        const int x0 = sp.screen_x;
        const int y0 = sp.screen_y;
        const int x1 = sp.screen_x + sp.width - 1;
        const int y1 = sp.screen_y + sp.height - 1;
        for (int x = x0; x <= x1; ++x) {
            if (sp.suppressed && ((x & 2) != 0)) continue;
            put_px(x, y0, r, g, b, a);
            put_px(x, y1, r, g, b, a);
        }
        for (int y = y0; y <= y1; ++y) {
            if (sp.suppressed && ((y & 2) != 0)) continue;
            put_px(x0, y, r, g, b, a);
            put_px(x1, y, r, g, b, a);
        }

        // Draw compact sprite index inside top-left corner
        draw_str3x5(x0 + 2, y0 + 2, std::to_string(sp.index), r, g, b);
    }

    // Compact summary pill in top-left corner
    std::string hdr = "OBJ:" + std::to_string(sprites.size());
    if (highlight_index >= 0) hdr += " #" + std::to_string(highlight_index);
    if (suppressed_count_ > 0u) hdr += " SUP:" + std::to_string(suppressed_count_);
    const int pw = static_cast<int>(hdr.size()) * 4 + 6;
    for (int y = 2; y < 11; ++y) {
        for (int x = 2; x < 2 + pw; ++x) {
            put_px(x, y, 12u, 18u, 36u, 210u);
        }
    }
    draw_str3x5(5, 4, hdr, 255u, 236u, 96u);
}

void PpuRenderer::render_tile_viewer_rgba(
    std::span<const u8> gfx_4bpp,
    std::span<const Rgba8, kCps2PaletteColors> live_palette,
    u32 base_tile,
    u8 pal_index,
    int width,
    int height,
    std::vector<u8>& out_rgba,
    bool clear_canvas) {
    if (width <= 0 || height <= 0) return;
    const std::size_t needed = static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4u;
    if (clear_canvas || out_rgba.size() != needed) {
        out_rgba.assign(needed, 0u);
    }

    auto put_px = [&](int x, int y, u8 r, u8 g, u8 b, u8 a) noexcept {
        if (x < 0 || x >= width || y < 0 || y >= height) return;
        const std::size_t off = (static_cast<std::size_t>(y) * static_cast<std::size_t>(width) + static_cast<std::size_t>(x)) * 4u;
        out_rgba[off + 0u] = r;
        out_rgba[off + 1u] = g;
        out_rgba[off + 2u] = b;
        out_rgba[off + 3u] = a;
    };

    // Centered modal panel (16 cols x 10 rows of 16x16 tiles = 256x160 grid)
    constexpr int kCols = 16;
    constexpr int kRows = 10;
    const int panel_w = kCols * 17 + 12; // 284 px
    const int panel_h = kRows * 17 + 24; // 194 px
    const int px0 = std::max(0, (width - panel_w) / 2);
    const int py0 = std::max(0, (height - panel_h) / 2);

    for (int y = 0; y < panel_h; ++y) {
        for (int x = 0; x < panel_w; ++x) {
            const bool brd = (x == 0 || y == 0 || x == panel_w - 1 || y == panel_h - 1);
            if (brd) put_px(px0 + x, py0 + y, 72u, 208u, 255u, 240u);
            else     put_px(px0 + x, py0 + y, 10u, 14u, 28u, 232u);
        }
    }

    const std::size_t pal_base = static_cast<std::size_t>(pal_index) * 16u;
    const int gx0 = px0 + 6;
    const int gy0 = py0 + 18;
    for (int row = 0; row < kRows; ++row) {
        for (int col = 0; col < kCols; ++col) {
            const u32 tile_code = base_tile + static_cast<u32>(row * kCols + col);
            const int tx0 = gx0 + col * 17;
            const int ty0 = gy0 + row * 17;
            for (int py = 0; py < 16; ++py) {
                for (int px = 0; px < 16; ++px) {
                    const u8 cidx = sample_sprite_tile16(gfx_4bpp, tile_code, px, py);
                    if (cidx == 15u) {
                        put_px(tx0 + px, ty0 + py, 20u, 26u, 44u, 235u);
                    } else {
                        const Rgba8 c = live_palette[pal_base + cidx];
                        put_px(tx0 + px, ty0 + py, c.r, c.g, c.b, 255u);
                    }
                }
            }
        }
    }
}

void PpuRenderer::render_palette_viewer_rgba(
    std::span<const Rgba8, kCps2PaletteColors> live_palette,
    int page,
    int width,
    int height,
    std::vector<u8>& out_rgba,
    bool clear_canvas) {
    if (width <= 0 || height <= 0) return;
    const std::size_t needed = static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4u;
    if (clear_canvas || out_rgba.size() != needed) {
        out_rgba.assign(needed, 0u);
    }

    auto put_px = [&](int x, int y, u8 r, u8 g, u8 b, u8 a) noexcept {
        if (x < 0 || x >= width || y < 0 || y >= height) return;
        const std::size_t off = (static_cast<std::size_t>(y) * static_cast<std::size_t>(width) + static_cast<std::size_t>(x)) * 4u;
        out_rgba[off + 0u] = r;
        out_rgba[off + 1u] = g;
        out_rgba[off + 2u] = b;
        out_rgba[off + 3u] = a;
    };

    const int clamped_page = std::clamp(page, 0, 4);
    const std::size_t start_pal = (clamped_page == 4) ? 224u : static_cast<std::size_t>(clamped_page) * 32u;

    // 32 subpalettes x 16 colors (each swatch 10x5 px, 1px gap -> 176x192 grid)
    constexpr int kSwW = 10;
    constexpr int kSwH = 5;
    const int panel_w = 16 * (kSwW + 1) + 28; // 204 px
    const int panel_h = 32 * (kSwH + 1) + 18; // 210 px
    const int px0 = std::max(0, (width - panel_w) / 2);
    const int py0 = std::max(0, (height - panel_h) / 2);

    for (int y = 0; y < panel_h; ++y) {
        for (int x = 0; x < panel_w; ++x) {
            const bool brd = (x == 0 || y == 0 || x == panel_w - 1 || y == panel_h - 1);
            if (brd) put_px(px0 + x, py0 + y, 255u, 208u, 64u, 240u);
            else     put_px(px0 + x, py0 + y, 10u, 14u, 28u, 236u);
        }
    }

    const int gx0 = px0 + 22;
    const int gy0 = py0 + 12;
    for (int row = 0; row < 32; ++row) {
        const std::size_t pal_off = (start_pal + static_cast<std::size_t>(row)) * 16u;
        const int ry0 = gy0 + row * (kSwH + 1);
        // Subtle 4-row group marker on left gutter
        const u8 g_col = ((row & 3) == 0) ? 220u : 96u;
        for (int y = 1; y < kSwH - 1; ++y) {
            put_px(px0 + 6, ry0 + y, g_col, g_col, 255u, 220u);
            put_px(px0 + 7, ry0 + y, g_col, g_col, 255u, 220u);
        }
        for (int col = 0; col < 16; ++col) {
            const Rgba8 c = live_palette[pal_off + static_cast<std::size_t>(col)];
            const int rx0 = gx0 + col * (kSwW + 1);
            for (int y = 0; y < kSwH; ++y) {
                for (int x = 0; x < kSwW; ++x) {
                    if (col == 15) {
                        const bool chk = ((x ^ y) & 2) != 0;
                        put_px(rx0 + x, ry0 + y, chk ? 60u : 28u, chk ? 60u : 28u, chk ? 72u : 40u, 255u);
                    } else {
                        put_px(rx0 + x, ry0 + y, c.r, c.g, c.b, 255u);
                    }
                }
            }
        }
    }
}

} // namespace xmvsf::hal
