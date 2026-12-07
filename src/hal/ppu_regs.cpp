#include "xmvsf/hal/ppu_regs.hpp"

#include <algorithm>

namespace xmvsf::hal {

Rgba8 decode_cps2_color(u16 entry, bool is_transparent_index) noexcept {
    if (is_transparent_index) {
        return Rgba8{0, 0, 0, 0};
    }

    // CPS-2 palette entry format: FFFF RRRR GGGG BBBB
    // Exact hardware schematic brightness curve: bright = 0x0F + (fade << 1) in [15..45] / 45 (1/3..1.0).
    const u32 bright = 0x0Fu + (static_cast<u32>((entry >> 12) & 0x0Fu) << 1);
    const u32 r4 = static_cast<u32>((entry >> 8) & 0x0Fu);
    const u32 g4 = static_cast<u32>((entry >> 4) & 0x0Fu);
    const u32 b4 = static_cast<u32>(entry & 0x0Fu);

    const u8 r = static_cast<u8>((r4 * 0x11u * bright) / 0x2Du);
    const u8 g = static_cast<u8>((g4 * 0x11u * bright) / 0x2Du);
    const u8 b = static_cast<u8>((b4 * 0x11u * bright) / 0x2Du);
    return Rgba8{r, g, b, 255u};
}

void PpuRegisters::reset() noexcept {
    cps_a_.fill(0);
    cps_b_.fill(0);
    // CPS-2 power-on disabled raster IRQ lines (0x80414E=0x0200, 0x804150/52=0x0106)
    cps_b_[0x0E / 2] = 0x0200u;
    cps_b_[0x10 / 2] = 0x0106u;
    cps_b_[0x12 / 2] = 0x0106u;
    obj_out_.fill(0);
    raster_slice_count_ = 0;
}

void PpuRegisters::begin_raster_frame() noexcept {
    raster_slices_[0].start_scanline = 0u;
    raster_slices_[0].cps_a = cps_a_;
    raster_slices_[0].cps_b = cps_b_;
    raster_slices_[0].obj_out = obj_out_;
    raster_slice_count_ = 1u;
}

void PpuRegisters::record_raster_split(u16 scanline) noexcept {
    if (raster_slice_count_ == 0u) {
        begin_raster_frame();
    }
    if (raster_slice_count_ < kMaxRasterSlices) {
        auto& sl = raster_slices_[raster_slice_count_++];
        sl.start_scanline = scanline;
        sl.cps_a = cps_a_;
        sl.cps_b = cps_b_;
        sl.obj_out = obj_out_;
    }
}

void PpuRegisters::write_cps_a16(u32 byte_offset, u16 value) noexcept {
    const std::size_t idx = (byte_offset >> 1) & (kCpsARegCount - 1u);
    cps_a_[idx] = value;
}

u16 PpuRegisters::read_cps_a16(u32 byte_offset) const noexcept {
    const std::size_t idx = (byte_offset >> 1) & (kCpsARegCount - 1u);
    return cps_a_[idx];
}

void PpuRegisters::write_cps_b16(u32 byte_offset, u16 value) noexcept {
    const std::size_t idx = (byte_offset >> 1) & (kCpsBRegCount - 1u);
    cps_b_[idx] = value;
}

u16 PpuRegisters::read_cps_b16(u32 byte_offset) const noexcept {
    const std::size_t idx = (byte_offset >> 1) & (kCpsBRegCount - 1u);

    // CPS-B hardware 16x16 unsigned multiplier (factor1 @ 0x00, factor2 @ 0x02 -> hi @ 0x04, lo @ 0x06)
    if (idx == 0x04 / 2 || idx == 0x06 / 2) {
        const u32 prod = static_cast<u32>(cps_b_[0]) * static_cast<u32>(cps_b_[1]);
        return (idx == 0x04 / 2)
            ? static_cast<u16>((prod >> 16) & 0xFFFFu)
            : static_cast<u16>(prod & 0xFFFFu);
    }

    return cps_b_[idx];
}

void PpuRegisters::write_obj_out16(u32 byte_offset, u16 value) noexcept {
    const std::size_t idx = (byte_offset >> 1);
    if (idx < kObjOutRegCount) {
        obj_out_[idx] = value;
    }
}

u16 PpuRegisters::read_obj_out16(u32 byte_offset) const noexcept {
    const std::size_t idx = (byte_offset >> 1);
    return (idx < kObjOutRegCount) ? obj_out_[idx] : 0u;
}

namespace {

[[nodiscard]] u32 vram_base_from_reg(u16 reg) noexcept {
    // CPS-A base registers point to 256-byte aligned blocks inside 0x900000..0x92FFFF.
    const u32 off = (static_cast<u32>(reg) << 8) & 0x3FFFFu;
    return (off < 0x30000u) ? off : (off & 0x2FFFFu);
}

} // namespace

u32 PpuRegisters::scroll1_vram_offset() const noexcept { return vram_base_from_reg(cps_a_[0x02 / 2]); }
u32 PpuRegisters::scroll2_vram_offset() const noexcept { return vram_base_from_reg(cps_a_[0x04 / 2]); }
u32 PpuRegisters::scroll3_vram_offset() const noexcept { return vram_base_from_reg(cps_a_[0x06 / 2]); }
u32 PpuRegisters::rowscroll_vram_offset() const noexcept { return vram_base_from_reg(cps_a_[0x08 / 2]); }
u32 PpuRegisters::palette_vram_offset() const noexcept { return vram_base_from_reg(cps_a_[0x0A / 2]); }

void PpuRegisters::extract_live_palette(
    std::span<const u8> vram_192kb,
    std::span<Rgba8, kCps2PaletteColors> out_rgba) const noexcept {
    const u32 base = palette_vram_offset();
    for (std::size_t i = 0; i < kCps2PaletteColors; ++i) {
        const std::size_t byte_off = base + i * 2u;
        const bool transparent = ((i & 0x0Fu) == 0x0Fu);
        if (byte_off + 1u < vram_192kb.size()) {
            const u16 entry = read_be16(vram_192kb.data() + byte_off);
            out_rgba[i] = decode_cps2_color(entry, transparent);
        } else {
            out_rgba[i] = decode_cps2_color(0u, transparent);
        }
    }
}

} // namespace xmvsf::hal
