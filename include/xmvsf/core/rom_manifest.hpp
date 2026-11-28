#pragma once

#include "xmvsf/core/types.hpp"

#include <array>
#include <cstddef>
#include <filesystem>
#include <span>
#include <string>
#include <vector>

namespace xmvsf::core {

enum class RomRegionKind {
    M68kProgram,
    Gfx,
    Z80Audio,
    QSoundSamples,
    Key
};

struct RomChipSpec {
    const char* filename;
    RomRegionKind region;
    std::size_t expected_size;
    u32 expected_crc32;
    const char* expected_sha1;
    std::size_t load_offset;
    u8 interleave_slot; ///< Used for GFX (0..3 inside 16 MB quad)
};

struct ChipVerificationResult {
    std::string filename;
    RomRegionKind region = RomRegionKind::M68kProgram;
    bool present = false;
    bool size_ok = false;
    bool crc32_ok = false;
    bool sha1_ok = false;
    std::size_t actual_size = 0;
    u32 actual_crc32 = 0;
    std::string actual_sha1;
};

/// Returns the complete chip specification for X-Men vs. Street Fighter (Euro 961023, parent set `xmvsf`).
[[nodiscard]] std::span<const RomChipSpec> xmvsf_euro_961023_specs() noexcept;

/// Computes IEEE 802.3 CRC-32.
[[nodiscard]] u32 compute_crc32(std::span<const u8> data) noexcept;

/// Computes lowercase hex SHA-1 digest (40 chars).
[[nodiscard]] std::string compute_sha1_hex(std::span<const u8> data);

/// Reads an entire binary file into memory.
[[nodiscard]] bool read_binary_file(
    const std::filesystem::path& path,
    std::vector<u8>& out,
    std::string& error_out);

/// Writes a buffer to a binary file (creating parent directories if needed).
[[nodiscard]] bool write_binary_file(
    const std::filesystem::path& path,
    std::span<const u8> data,
    std::string& error_out);

/// Verifies all ROM chips in a directory against the `xmvsf` (Euro 961023) manifest.
[[nodiscard]] std::vector<ChipVerificationResult> verify_xmvsf_directory(
    const std::filesystem::path& rom_dir);

} // namespace xmvsf::core
