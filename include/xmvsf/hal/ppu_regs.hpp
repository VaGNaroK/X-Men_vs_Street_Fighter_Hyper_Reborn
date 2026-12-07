#pragma once

#include "xmvsf/core/types.hpp"

#include <array>
#include <span>

namespace xmvsf::hal {

/// Standard CPS-2 PPU constants.
inline constexpr int kCps2NativeWidth  = 384;
inline constexpr int kCps2NativeHeight = 224;
inline constexpr double kCps2RefreshHz = 59.637405;
inline constexpr std::size_t kCps2PaletteColors = 4096; // 6 pages x 32 palettes x 16 colors (or 256 palettes x 16)

/// RGBA8 color unpacked from CPS-2 16-bit palette word (FFFF RRRR GGGG BBBB).
struct Rgba8 {
    u8 r = 0;
    u8 g = 0;
    u8 b = 0;
    u8 a = 255;
};

/// Decodes one CPS-2 16-bit palette entry (`FFFF RRRR GGGG BBBB`) into RGBA8.
/// The upper 4 bits control per-color brightness/fade (0x0 = 50% dim, 0xF = 100% bright).
[[nodiscard]] Rgba8 decode_cps2_color(u16 entry, bool is_transparent_index = false) noexcept;

/// CPS-A, CPS-B, and CPS-2 Object Output register block.
class PpuRegisters {
public:
    static constexpr std::size_t kCpsARegCount = 32;  // 0x40 bytes (0x800100..0x80013F)
    static constexpr std::size_t kCpsBRegCount = 32;  // 0x40 bytes (0x800140..0x80017F)
    static constexpr std::size_t kObjOutRegCount = 6; // 0x0C bytes (0x400000..0x40000B)
    static constexpr std::size_t kMaxRasterSlices = 4;

    /// Snapshot of scanline-varying PPU registers captured at top-of-frame and on Level 4 Raster IRQs.
    struct RasterSlice {
        u16 start_scanline = 0; // CPS-2 raster scanline (visible frame starts at scanline 16)
        std::array<u16, kCpsARegCount> cps_a{};
        std::array<u16, kCpsBRegCount> cps_b{};
        std::array<u16, kObjOutRegCount> obj_out{};
    };

    void reset() noexcept;

    /// Captures the top-of-frame PPU register state (scanline 0) for scanline-accurate rendering.
    void begin_raster_frame() noexcept;

    /// Captures a mid-frame raster split register state after a Level 4 Raster IRQ at `scanline`.
    void record_raster_split(u16 scanline) noexcept;

    [[nodiscard]] std::size_t raster_slice_count() const noexcept { return raster_slice_count_; }
    [[nodiscard]] std::span<const RasterSlice> raster_slices() const noexcept {
        return std::span<const RasterSlice>(raster_slices_.data(), raster_slice_count_);
    }

    void write_cps_a16(u32 byte_offset, u16 value) noexcept;
    [[nodiscard]] u16 read_cps_a16(u32 byte_offset) const noexcept;

    void write_cps_b16(u32 byte_offset, u16 value) noexcept;
    [[nodiscard]] u16 read_cps_b16(u32 byte_offset) const noexcept;

    void write_obj_out16(u32 byte_offset, u16 value) noexcept;
    [[nodiscard]] u16 read_obj_out16(u32 byte_offset) const noexcept;

    // Convenience CPS-A accessors (offsets into 192 KB VRAM 0x900000..0x92FFFF)
    [[nodiscard]] u32 scroll1_vram_offset() const noexcept;
    [[nodiscard]] u32 scroll2_vram_offset() const noexcept;
    [[nodiscard]] u32 scroll3_vram_offset() const noexcept;
    [[nodiscard]] u32 rowscroll_vram_offset() const noexcept;
    [[nodiscard]] u32 palette_vram_offset() const noexcept;

    [[nodiscard]] u16 scroll1_x() const noexcept { return cps_a_[0x0C / 2]; }
    [[nodiscard]] u16 scroll1_y() const noexcept { return cps_a_[0x0E / 2]; }
    [[nodiscard]] u16 scroll2_x() const noexcept { return cps_a_[0x10 / 2]; }
    [[nodiscard]] u16 scroll2_y() const noexcept { return cps_a_[0x12 / 2]; }
    [[nodiscard]] u16 scroll3_x() const noexcept { return cps_a_[0x14 / 2]; }
    [[nodiscard]] u16 scroll3_y() const noexcept { return cps_a_[0x16 / 2]; }
    [[nodiscard]] u16 rowscroll_start() const noexcept { return cps_a_[0x20 / 2]; }
    [[nodiscard]] u16 video_control() const noexcept { return cps_a_[0x22 / 2]; }

    // CPS-B-21 video control & priority masks (0x804140..0x80417F)
    [[nodiscard]] u16 layer_control() const noexcept { return cps_b_[0x26 / 2]; }
    [[nodiscard]] u16 priority_mask(int group) const noexcept {
        return cps_b_[static_cast<std::size_t>((0x28 + (group & 3) * 2) / 2)];
    }
    [[nodiscard]] u16 palette_control() const noexcept { return cps_b_[0x30 / 2]; }

    // CPS-2 Object Output accessors (0x400000..0x40000B)
    [[nodiscard]] u16 obj_priority_ctrl() const noexcept { return obj_out_[0x04 / 2]; }
    [[nodiscard]] u16 obj_x_offset() const noexcept { return obj_out_[0x08 / 2]; }
    [[nodiscard]] u16 obj_y_offset() const noexcept { return obj_out_[0x0A / 2]; }

    // CPS-B Raster IRQ scanlines (Level 4 IRQ triggers: 0x80414E = Line 0, 0x804150 = Line 1, 0x804152 = Line 2)
    [[nodiscard]] u16 raster_irq_line0() const noexcept { return cps_b_[0x0E / 2]; }
    [[nodiscard]] u16 raster_irq_line1() const noexcept { return cps_b_[0x10 / 2]; }
    [[nodiscard]] u16 raster_irq_line2() const noexcept { return cps_b_[0x12 / 2]; }

    /// Extracts all 4096 live colors from VRAM using the CPS-A Palette Base register.
    void extract_live_palette(std::span<const u8> vram_192kb, std::span<Rgba8, kCps2PaletteColors> out_rgba) const noexcept;

    [[nodiscard]] const std::array<u16, kCpsARegCount>& cps_a_raw() const noexcept { return cps_a_; }
    [[nodiscard]] const std::array<u16, kCpsBRegCount>& cps_b_raw() const noexcept { return cps_b_; }
    [[nodiscard]] const std::array<u16, kObjOutRegCount>& obj_out_raw() const noexcept { return obj_out_; }

    std::array<u16, kCpsARegCount>& cps_a_mut() noexcept { return cps_a_; }
    std::array<u16, kCpsBRegCount>& cps_b_mut() noexcept { return cps_b_; }
    std::array<u16, kObjOutRegCount>& obj_out_mut() noexcept { return obj_out_; }

private:
    std::array<u16, kCpsARegCount> cps_a_{};
    std::array<u16, kCpsBRegCount> cps_b_{};
    std::array<u16, kObjOutRegCount> obj_out_{};

    std::array<RasterSlice, kMaxRasterSlices> raster_slices_{};
    std::size_t raster_slice_count_ = 0;
};

} // namespace xmvsf::hal
