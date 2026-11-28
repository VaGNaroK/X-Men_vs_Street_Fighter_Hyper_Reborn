#pragma once

#include "xmvsf/core/types.hpp"

#include <array>
#include <filesystem>
#include <span>
#include <string>
#include <vector>

namespace xmvsf::core {

/// CPS-2 GFX bank size for the recursive 64-bit unshuffle step (2 MB).
inline constexpr std::size_t kCps2GfxUnshuffleBankBytes = 0x200000u;

/// Total GFX ROM size for X-Men vs. Street Fighter (8 chips x 4 MB = 32 MB).
inline constexpr std::size_t kXmvsfGfxTotalBytes = 0x2000000u;

/// Interleaves 4 GFX ROM chips (4 MB each) using MAME's ROM_LOAD64_WORD stride (+0, +2, +4, +6)
/// into a 16 MB contiguous buffer.
void interleave_cps2_gfx_quad(
    const std::array<std::span<const u8>, 4>& chips,
    std::span<u8> dst_16mb);

/// Performs CPS-2 recursive 64-bit unshuffle in 2 MB banks followed by CPS-1/CPS-2 4bpp
/// bitplane-to-chunky conversion in-place.
///
/// Output format (identical to MAME's decoded GFX region):
/// - Every 4 bytes hold 8 pixels (4 bits per pixel, nibble 0 = leftmost pixel, nibble 7 = rightmost pixel).
/// - Pixel value 15 (0xF) is transparent.
/// - 16x16 tiles (OBJ sprites & Scroll 2): 128 bytes/tile (16 rows x 8 bytes/row).
/// - 8x8 tiles (Scroll 1): 64 bytes/tile (8 rows x 8 bytes/row, using left 4 bytes or offset +4).
/// - 32x32 tiles (Scroll 3): 512 bytes/tile (32 rows x 16 bytes/row).
void decode_cps2_gfx_inplace(std::span<u8> gfx_buffer);

/// Unpacks a single 16x16 4bpp tile into 256 palette-index bytes (0..15, 15 = transparent).
void unpack_tile_16x16(std::span<const u8> decoded_gfx, u32 tile_index, std::span<u8, 256> out_indices) noexcept;

/// Writes a grayscale/false-color PPM preview contact sheet of 16x16 tiles for visual verification.
bool write_tile16_contact_sheet_ppm(
    const std::filesystem::path& out_path,
    std::span<const u8> decoded_gfx,
    u32 first_tile,
    u32 tile_count,
    u32 columns,
    std::string& error_out);

} // namespace xmvsf::core
