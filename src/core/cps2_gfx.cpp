#include "xmvsf/core/cps2_gfx.hpp"

#include <algorithm>
#include <array>
#include <cassert>
#include <cstring>
#include <fstream>
#include <stdexcept>

namespace xmvsf::core {

namespace {

struct Block64 {
    std::array<u8, 8> bytes;
};

void unshuffle_blocks(Block64* buf, std::size_t len) noexcept {
    if (len == 2) {
        return;
    }
    assert((len % 4) == 0);

    const std::size_t half = len / 2;
    unshuffle_blocks(buf, half);
    unshuffle_blocks(buf + half, half);

    const std::size_t quarter = half / 2;
    for (std::size_t i = 0; i < quarter; ++i) {
        std::swap(buf[quarter + i], buf[half + i]);
    }
}

void cps1_bitplane_decode_inplace(std::span<u8> gfx_buffer) noexcept {
    const std::size_t dwords = gfx_buffer.size() / 4u;
    for (std::size_t i = 0; i < dwords; ++i) {
        const std::size_t base = i * 4u;
        const u32 src =
            static_cast<u32>(gfx_buffer[base + 0]) |
            (static_cast<u32>(gfx_buffer[base + 1]) << 8) |
            (static_cast<u32>(gfx_buffer[base + 2]) << 16) |
            (static_cast<u32>(gfx_buffer[base + 3]) << 24);

        u32 dwval = 0;
        for (int j = 0; j < 8; ++j) {
            const u32 mask = (0x80808080u >> j) & src;
            u32 n = 0;
            if (mask & 0x000000FFu) n |= 1u;
            if (mask & 0x0000FF00u) n |= 2u;
            if (mask & 0x00FF0000u) n |= 4u;
            if (mask & 0xFF000000u) n |= 8u;
            dwval |= n << (j * 4);
        }

        gfx_buffer[base + 0] = static_cast<u8>((dwval >> 0) & 0xFFu);
        gfx_buffer[base + 1] = static_cast<u8>((dwval >> 8) & 0xFFu);
        gfx_buffer[base + 2] = static_cast<u8>((dwval >> 16) & 0xFFu);
        gfx_buffer[base + 3] = static_cast<u8>((dwval >> 24) & 0xFFu);
    }
}

} // namespace

void interleave_cps2_gfx_quad(
    const std::array<std::span<const u8>, 4>& chips,
    std::span<u8> dst_16mb) {
    const std::size_t chip_size = chips[0].size();
    for (int s = 1; s < 4; ++s) {
        if (chips[static_cast<std::size_t>(s)].size() != chip_size) {
            throw std::invalid_argument("interleave_cps2_gfx_quad: all 4 GFX chips must have equal size");
        }
    }
    if ((chip_size % 2u) != 0 || dst_16mb.size() != chip_size * 4u) {
        throw std::invalid_argument("interleave_cps2_gfx_quad: destination size must be 4x chip size");
    }

    const std::size_t word_count = chip_size / 2u;
    for (std::size_t slot = 0; slot < 4u; ++slot) {
        const auto& src = chips[slot];
        const std::size_t byte_off = slot * 2u;
        for (std::size_t w = 0; w < word_count; ++w) {
            dst_16mb[w * 8u + byte_off + 0u] = src[w * 2u + 0u];
            dst_16mb[w * 8u + byte_off + 1u] = src[w * 2u + 1u];
        }
    }
}

void decode_cps2_gfx_inplace(std::span<u8> gfx_buffer) {
    if (gfx_buffer.empty() || (gfx_buffer.size() % kCps2GfxUnshuffleBankBytes) != 0) {
        throw std::invalid_argument("decode_cps2_gfx_inplace: buffer size must be a non-zero multiple of 2 MB");
    }

    constexpr std::size_t kBlocksPerBank = kCps2GfxUnshuffleBankBytes / sizeof(Block64);
    std::vector<Block64> scratch(kBlocksPerBank);

    for (std::size_t off = 0; off < gfx_buffer.size(); off += kCps2GfxUnshuffleBankBytes) {
        std::memcpy(scratch.data(), gfx_buffer.data() + off, kCps2GfxUnshuffleBankBytes);
        unshuffle_blocks(scratch.data(), kBlocksPerBank);
        std::memcpy(gfx_buffer.data() + off, scratch.data(), kCps2GfxUnshuffleBankBytes);
    }

    cps1_bitplane_decode_inplace(gfx_buffer);
}

void unpack_tile_16x16(
    std::span<const u8> decoded_gfx,
    u32 tile_index,
    std::span<u8, 256> out_indices) noexcept {
    const std::size_t base = static_cast<std::size_t>(tile_index) * 128u;
    if (base + 128u > decoded_gfx.size()) {
        std::fill(out_indices.begin(), out_indices.end(), static_cast<u8>(15u));
        return;
    }

    for (std::size_t y = 0; y < 16u; ++y) {
        const std::size_t row_off = base + y * 8u;
        for (std::size_t bx = 0; bx < 8u; ++bx) {
            const u8 packed = decoded_gfx[row_off + bx];
            out_indices[y * 16u + bx * 2u + 0u] = static_cast<u8>(packed & 0x0Fu);
            out_indices[y * 16u + bx * 2u + 1u] = static_cast<u8>((packed >> 4) & 0x0Fu);
        }
    }
}

bool write_tile16_contact_sheet_ppm(
    const std::filesystem::path& out_path,
    std::span<const u8> decoded_gfx,
    u32 first_tile,
    u32 tile_count,
    u32 columns,
    std::string& error_out) {
    if (columns == 0 || tile_count == 0) {
        error_out = "columns and tile_count must be > 0";
        return false;
    }

    const u32 rows = (tile_count + columns - 1u) / columns;
    const u32 width = columns * 16u;
    const u32 height = rows * 16u;

    // 16-entry debug palette (index 15 = transparent checkerboard/magenta-tinted dark slate)
    static constexpr std::array<std::array<u8, 3>, 16> kDebugPal = {{
        {24,  24,  32},
        {64,  72,  96},
        {104, 118, 148},
        {152, 168, 196},
        {204, 214, 232},
        {245, 245, 250},
        {224, 172, 105},
        {196, 128, 72},
        {214, 68,  68},
        {160, 40,  48},
        {72,  148, 224},
        {44,  92,  172},
        {84,  188, 112},
        {236, 208, 72},
        {188, 96,  212},
        {16,  20,  26}, // transparent background
    }};

    std::vector<u8> rgb(static_cast<std::size_t>(width) * height * 3u, 16u);
    std::array<u8, 256> tile_px{};

    for (u32 i = 0; i < tile_count; ++i) {
        unpack_tile_16x16(decoded_gfx, first_tile + i, tile_px);
        const u32 gx = (i % columns) * 16u;
        const u32 gy = (i / columns) * 16u;
        for (u32 y = 0; y < 16u; ++y) {
            for (u32 x = 0; x < 16u; ++x) {
                const u8 idx = tile_px[y * 16u + x];
                const auto& c = kDebugPal[idx & 0x0Fu];
                const std::size_t dst = (static_cast<std::size_t>(gy + y) * width + (gx + x)) * 3u;
                rgb[dst + 0] = c[0];
                rgb[dst + 1] = c[1];
                rgb[dst + 2] = c[2];
            }
        }
    }

    if (out_path.has_parent_path()) {
        std::error_code ec;
        std::filesystem::create_directories(out_path.parent_path(), ec);
    }

    std::ofstream ofs(out_path, std::ios::binary);
    if (!ofs) {
        error_out = "failed to open output PPM: " + out_path.string();
        return false;
    }

    ofs << "P6\n" << width << " " << height << "\n255\n";
    ofs.write(reinterpret_cast<const char*>(rgb.data()), static_cast<std::streamsize>(rgb.size()));
    if (!ofs) {
        error_out = "failed while writing PPM: " + out_path.string();
        return false;
    }
    return true;
}

} // namespace xmvsf::core
