#include "xmvsf/core/cps2_crypt.hpp"
#include "xmvsf/core/cps2_gfx.hpp"
#include "xmvsf/core/rom_manifest.hpp"

#include <algorithm>
#include <array>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;
using namespace xmvsf;
using namespace xmvsf::core;

namespace {

void print_usage(const char* argv0) {
    std::cout
        << "Usage: " << argv0 << " --rom-dir <dir> --out-dir <dir> [options]\n\n"
        << "Phase 1 CPS-2 Asset & ROM Extractor for X-Men vs. Street Fighter (Euro 961023)\n\n"
        << "Options:\n"
        << "  --rom-dir <dir>         Directory containing unpacked xmvsf ROM chips\n"
        << "  --out-dir <dir>         Output directory for extracted binary assets\n"
        << "  --key <path>            Explicit path to 20-byte xmvsf.key file\n"
        << "  --key-hex <40-hex>      Provide the 20-byte CPS-2 key directly as hex\n"
        << "  --dump-tiles-ppm <path> Export a 16x16 tile preview contact sheet (PPM)\n"
        << "  --verify-only           Only verify ROM checksums without writing assets\n"
        << "  --skip-gfx              Skip 32 MB GFX decoding (faster for M68k-only work)\n"
        << "  -h, --help              Show this help\n";
}

std::optional<std::array<u8, 20>> parse_hex_key20(const std::string& hex) {
    std::string clean;
    clean.reserve(40);
    for (char c : hex) {
        if (c != ' ' && c != ':' && c != '-') clean.push_back(c);
    }
    if (clean.size() != 40) return std::nullopt;

    auto nibble = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };

    std::array<u8, 20> out{};
    for (std::size_t i = 0; i < 20; ++i) {
        const int hi = nibble(clean[i * 2]);
        const int lo = nibble(clean[i * 2 + 1]);
        if (hi < 0 || lo < 0) return std::nullopt;
        out[i] = static_cast<u8>((hi << 4) | lo);
    }
    return out;
}

void dump_m68k_vectors(std::span<const u8> rom_data_be, std::span<const u8> rom_opcodes_be, const char* label) {
    if (rom_data_be.size() < 0x100) return;
    const auto reset_src = rom_opcodes_be.empty() ? rom_data_be : rom_opcodes_be;
    std::cout << "\nM68k Vector Table (" << label << "):\n";
    auto rvec = [&](u32 addr) -> u32 { return read_be32(reset_src.data() + addr); };
    auto dvec = [&](u32 addr) -> u32 { return read_be32(rom_data_be.data() + addr); };
    std::printf("  [0x0000] Initial SSP : 0x%08X  (opcode bus)\n", rvec(0x00));
    std::printf("  [0x0004] Initial PC  : 0x%08X  (opcode bus)\n", rvec(0x04));
    std::printf("  [0x0008] Bus Error   : 0x%08X  (data bus)\n", dvec(0x08));
    std::printf("  [0x000C] Addr Error  : 0x%08X  (data bus)\n", dvec(0x0C));
    std::printf("  [0x0010] Illegal Ins : 0x%08X  (data bus)\n", dvec(0x10));
    std::printf("  [0x0068] Level 2 IRQ : 0x%08X  (V-Blank @ 59.6374 Hz)\n", dvec(0x68));
    std::printf("  [0x0070] Level 4 IRQ : 0x%08X  (Raster / H-Blank)\n", dvec(0x70));
    std::printf("  [0x0078] Level 6 IRQ : 0x%08X  (V-Blank + Raster)\n", dvec(0x78));
}

} // namespace

int main(int argc, char** argv) {
    fs::path rom_dir;
    fs::path out_dir;
    fs::path key_path;
    fs::path ppm_path;
    std::string key_hex;
    bool verify_only = false;
    bool skip_gfx = false;

    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "-h" || arg == "--help") {
            print_usage(argv[0]);
            return 0;
        } else if (arg == "--rom-dir" && i + 1 < argc) {
            rom_dir = argv[++i];
        } else if (arg == "--out-dir" && i + 1 < argc) {
            out_dir = argv[++i];
        } else if (arg == "--key" && i + 1 < argc) {
            key_path = argv[++i];
        } else if (arg == "--key-hex" && i + 1 < argc) {
            key_hex = argv[++i];
        } else if (arg == "--dump-tiles-ppm" && i + 1 < argc) {
            ppm_path = argv[++i];
        } else if (arg == "--verify-only") {
            verify_only = true;
        } else if (arg == "--skip-gfx") {
            skip_gfx = true;
        } else {
            std::cerr << "Unknown or incomplete option: " << arg << "\n";
            print_usage(argv[0]);
            return 1;
        }
    }

    if (rom_dir.empty()) {
        std::cerr << "Error: --rom-dir is required.\n";
        print_usage(argv[0]);
        return 1;
    }
    if (!verify_only && out_dir.empty()) {
        out_dir = rom_dir / "extracted";
    }

    std::cout << "=== XMVSF Phase 1 Extractor (CPS-2 Euro 961023) ===\n";
    std::cout << "ROM directory : " << rom_dir.string() << "\n";
    if (!verify_only) {
        std::cout << "Output dir    : " << out_dir.string() << "\n";
    }

    // 1. Verify ROM set
    const auto ver = verify_xmvsf_directory(rom_dir);
    bool all_core_roms_ok = true;
    bool key_present_in_dir = false;

    std::cout << "\nROM Verification:\n";
    for (const auto& r : ver) {
        const bool ok = r.present && r.size_ok && r.crc32_ok && r.sha1_ok;
        if (r.region == RomRegionKind::Key) {
            key_present_in_dir = ok;
        } else if (!ok) {
            all_core_roms_ok = false;
        }

        const char* status = ok ? "OK" : (r.present ? "MISMATCH" : "MISSING");
        std::printf("  %-10s  [%-8s]  size=%-8zu  crc=%08X\n",
                    r.filename.c_str(), status, r.actual_size, r.actual_crc32);
    }

    if (!all_core_roms_ok) {
        std::cerr << "\nError: One or more core ROM chips are missing or failed SHA-1 verification.\n";
        return 2;
    }

    if (verify_only) {
        std::cout << "\nVerification complete (key in rom-dir: " << (key_present_in_dir ? "YES" : "NO") << ").\n";
        return 0;
    }

    std::string err;

    // 2. Load M68k Program ROMs (3.5 MB = 0x380000 bytes, ROM_LOAD16_WORD_SWAP)
    constexpr std::size_t kM68kBytes = 0x380000u;
    std::vector<u16> m68k_words(kM68kBytes / 2u, 0u);
    std::vector<u8> rom_data_be(kM68kBytes, 0u);

    for (const auto& spec : xmvsf_euro_961023_specs()) {
        if (spec.region != RomRegionKind::M68kProgram) continue;
        std::vector<u8> chip;
        if (!read_binary_file(rom_dir / spec.filename, chip, err)) {
            std::cerr << "Error: " << err << "\n";
            return 3;
        }
        const std::size_t word_base = spec.load_offset / 2u;
        const std::size_t word_count = chip.size() / 2u;
        for (std::size_t w = 0; w < word_count; ++w) {
            // ROM_LOAD16_WORD_SWAP: raw file stores [lo, hi] for each M68k big-endian 16-bit word.
            const u16 word = static_cast<u16>(chip[w * 2u] | (static_cast<u16>(chip[w * 2u + 1u]) << 8));
            m68k_words[word_base + w] = word;
            write_be16(&rom_data_be[spec.load_offset + w * 2u], word);
        }
    }

    if (!write_binary_file(out_dir / "rom_data.bin", rom_data_be, err)) {
        std::cerr << "Error: " << err << "\n";
        return 3;
    }
    std::cout << "\nWrote " << (out_dir / "rom_data.bin").string() << " (" << rom_data_be.size() << " bytes)\n";

    // 3. Optional CPS-2 M68k Opcode Decryption (requires 20-byte xmvsf.key)
    std::optional<std::array<u8, 20>> raw_key;
    if (!key_hex.empty()) {
        raw_key = parse_hex_key20(key_hex);
        if (!raw_key) {
            std::cerr << "Error: --key-hex must be exactly 40 hexadecimal characters (20 bytes).\n";
            return 4;
        }
    } else {
        fs::path effective_key = key_path.empty() ? (rom_dir / "xmvsf.key") : key_path;
        if (fs::exists(effective_key)) {
            std::vector<u8> kb;
            if (!read_binary_file(effective_key, kb, err) || kb.size() != 20u) {
                std::cerr << "Error: invalid key file (expected 20 bytes): " << effective_key.string() << "\n";
                return 4;
            }
            std::array<u8, 20> arr{};
            std::copy(kb.begin(), kb.end(), arr.begin());
            raw_key = arr;
        }
    }

    bool decrypted_ok = false;
    Cps2KeyInfo key_info{};
    if (raw_key) {
        key_info = parse_cps2_key(*raw_key);
        std::printf("Parsed CPS-2 key: master=0x%08X:0x%08X range=[0x%06X..0x%06X] obj_hi=0x%04X\n",
                    key_info.master_key[0], key_info.master_key[1],
                    key_info.lower_byte, key_info.upper_byte, key_info.obj_output_hi);

        std::vector<u16> dec_words(m68k_words.size(), 0u);
        cps2_decrypt_opcodes(m68k_words, dec_words, key_info);

        std::vector<u8> rom_opcodes_be(kM68kBytes, 0u);
        for (std::size_t w = 0; w < dec_words.size(); ++w) {
            write_be16(&rom_opcodes_be[w * 2u], dec_words[w]);
        }
        if (!write_binary_file(out_dir / "rom_opcodes.bin", rom_opcodes_be, err)) {
            std::cerr << "Error: " << err << "\n";
            return 3;
        }
        decrypted_ok = true;
        std::cout << "Wrote " << (out_dir / "rom_opcodes.bin").string() << " (" << rom_opcodes_be.size() << " bytes)\n";
        dump_m68k_vectors(rom_data_be, rom_opcodes_be, "CPS-2 Dual-View: decrypted reset + data IRQ vectors");
    } else {
        std::cout << "[WARN] xmvsf.key not found — skipped rom_opcodes.bin decryption.\n"
                  << "       Supply xmvsf.key via --rom-dir, --key <path>, or --key-hex <40hex> to generate rom_opcodes.bin.\n";
        dump_m68k_vectors(rom_data_be, {}, "raw unswapped data view — reset vectors 0x00/0x04 still encrypted");
    }

    // 4. Extract Z80 Program ROM (0x48000 bytes, preserving 0x8000..0xFFFF banked window)
    {
        std::vector<u8> z01, z02;
        if (!read_binary_file(rom_dir / "xvs.01", z01, err) ||
            !read_binary_file(rom_dir / "xvs.02", z02, err)) {
            std::cerr << "Error: " << err << "\n";
            return 3;
        }
        std::vector<u8> z80_rom(0x48000u, 0xFFu);
        std::copy_n(z01.begin(), 0x08000u, z80_rom.begin());
        std::copy_n(z01.begin() + 0x08000u, 0x18000u, z80_rom.begin() + 0x10000u);
        std::copy_n(z02.begin(), 0x20000u, z80_rom.begin() + 0x28000u);

        if (!write_binary_file(out_dir / "z80_prog.bin", z80_rom, err)) {
            std::cerr << "Error: " << err << "\n";
            return 3;
        }
        std::cout << "\nWrote " << (out_dir / "z80_prog.bin").string() << " (" << z80_rom.size() << " bytes)\n";
    }

    // 5. Extract QSound PCM Sample ROMs (4 MB, ROM_LOAD16_WORD_SWAP)
    {
        std::vector<u8> q11, q12;
        if (!read_binary_file(rom_dir / "xvs.11m", q11, err) ||
            !read_binary_file(rom_dir / "xvs.12m", q12, err)) {
            std::cerr << "Error: " << err << "\n";
            return 3;
        }
        std::vector<u8> qsound(0x400000u, 0u);
        auto copy_swapped = [](const std::vector<u8>& src, u8* dst) {
            for (std::size_t i = 0; i < src.size(); i += 2u) {
                dst[i + 0u] = src[i + 1u];
                dst[i + 1u] = src[i + 0u];
            }
        };
        copy_swapped(q11, qsound.data());
        copy_swapped(q12, qsound.data() + 0x200000u);

        if (!write_binary_file(out_dir / "qsound_pcm.bin", qsound, err)) {
            std::cerr << "Error: " << err << "\n";
            return 3;
        }
        std::cout << "Wrote " << (out_dir / "qsound_pcm.bin").string() << " (" << qsound.size() << " bytes)\n";
    }

    // 6. Decode 32 MB GFX ROMs -> 4bpp indexed linear tiles
    if (!skip_gfx) {
        std::cout << "Decoding 32 MB CPS-2 GFX ROMs (interleave + 2MB unshuffle + 4bpp bitplanes)...\n";
        std::vector<u8> gfx(kXmvsfGfxTotalBytes, 0u);

        const std::array<std::array<const char*, 4>, 2> quads = {{
            {"xvs.13m", "xvs.15m", "xvs.17m", "xvs.19m"},
            {"xvs.14m", "xvs.16m", "xvs.18m", "xvs.20m"},
        }};

        for (std::size_t q = 0; q < 2u; ++q) {
            std::array<std::vector<u8>, 4> chip_data;
            std::array<std::span<const u8>, 4> chip_spans;
            for (std::size_t s = 0; s < 4u; ++s) {
                if (!read_binary_file(rom_dir / quads[q][s], chip_data[s], err)) {
                    std::cerr << "Error: " << err << "\n";
                    return 3;
                }
                chip_spans[s] = chip_data[s];
            }
            interleave_cps2_gfx_quad(chip_spans, std::span<u8>(gfx.data() + q * 0x1000000u, 0x1000000u));
        }

        decode_cps2_gfx_inplace(gfx);

        if (!write_binary_file(out_dir / "gfx_4bpp.bin", gfx, err)) {
            std::cerr << "Error: " << err << "\n";
            return 3;
        }
        std::cout << "Wrote " << (out_dir / "gfx_4bpp.bin").string()
                  << " (" << gfx.size() << " bytes, " << (gfx.size() / 128u) << " 16x16 tiles)\n";

        if (!ppm_path.empty()) {
            if (!write_tile16_contact_sheet_ppm(ppm_path, gfx, 0, 512, 32, err)) {
                std::cerr << "Error writing PPM: " << err << "\n";
                return 3;
            }
            std::cout << "Wrote tile preview contact sheet: " << ppm_path.string() << "\n";
        }
    }

    // 7. Write JSON manifest
    {
        std::ostringstream js;
        js << "{\n"
           << "  \"game\": \"xmvsf\",\n"
           << "  \"revision\": \"Euro 961023\",\n"
           << "  \"m68k_rom_bytes\": " << kM68kBytes << ",\n"
           << "  \"opcodes_decrypted\": " << (decrypted_ok ? "true" : "false") << ",\n"
           << "  \"gfx_decoded\": " << (!skip_gfx ? "true" : "false") << ",\n"
           << "  \"z80_rom_bytes\": 294912,\n"
           << "  \"qsound_pcm_bytes\": 4194304\n"
           << "}\n";
        const std::string s = js.str();
        std::span<const u8> bytes(reinterpret_cast<const u8*>(s.data()), s.size());
        if (!write_binary_file(out_dir / "manifest.json", bytes, err)) {
            std::cerr << "Error: " << err << "\n";
            return 3;
        }
        std::cout << "Wrote " << (out_dir / "manifest.json").string() << "\n";
    }

    std::cout << "\nPhase 1 extraction finished successfully.\n";
    return 0;
}
