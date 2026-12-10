#include "xmvsf/core/rom_manifest.hpp"

#include <array>
#include <cstdio>
#include <cstring>
#include <fstream>

namespace xmvsf::core {

namespace {

constexpr std::array<RomChipSpec, 20> kXmvsfEuro961004Specs = {{
    // M68k Program ROMs (3.5 MB total, loaded 16-bit word-swapped)
    {"xvse.03f", RomRegionKind::M68kProgram, 0x080000u, 0xDB06413Fu, "c6d8aa1e43fc541e5b4e938258f27ab9ee30ca33", 0x000000u, 0},
    {"xvse.04f", RomRegionKind::M68kProgram, 0x080000u, 0xEF015AEFu, "d3504cb8c38f720b1f4528157266db60c8c6c075", 0x080000u, 0},
    {"xvs.05a",  RomRegionKind::M68kProgram, 0x080000u, 0x7DB6025Du, "2d74f48f83f45359bfaca28ab686625766af12ee", 0x100000u, 0},
    {"xvs.06a",  RomRegionKind::M68kProgram, 0x080000u, 0xE8E2C75Cu, "929408cb5d98e95cec75ea58e4701b0cbdbcd016", 0x180000u, 0},
    {"xvs.07",   RomRegionKind::M68kProgram, 0x080000u, 0x08F0ABEDu, "ef16c376232dba63b0b9bc3aa0640f9001ccb68a", 0x200000u, 0},
    {"xvs.08",   RomRegionKind::M68kProgram, 0x080000u, 0x81929675u, "19cf7afbc1daaefec40195e40ba74970f3906a1c", 0x280000u, 0},
    {"xvs.09",   RomRegionKind::M68kProgram, 0x080000u, 0x9641F36Bu, "dcba3482d1ba37ccfb30d402793ee063c6621aed", 0x300000u, 0},

    // GFX ROMs (32 MB total: 2 quads x 16 MB via ROM_LOAD64_WORD)
    {"xvs.13m",  RomRegionKind::Gfx, 0x400000u, 0xF6684EFDu, "c0a2f3a9e82ab8b084a500aec71ac633e947328c", 0x0000000u, 0},
    {"xvs.15m",  RomRegionKind::Gfx, 0x400000u, 0x29109221u, "898b8f678fd03c462ce0d8eb7fb3441ef601085b", 0x0000000u, 1},
    {"xvs.17m",  RomRegionKind::Gfx, 0x400000u, 0x92DB3474u, "7b6f4c8ebfdac167b25f35029068b6253c141fe6", 0x0000000u, 2},
    {"xvs.19m",  RomRegionKind::Gfx, 0x400000u, 0x3733473Cu, "6579da7145c95b3ad00844a5fc8c2e22c23365e2", 0x0000000u, 3},
    {"xvs.14m",  RomRegionKind::Gfx, 0x400000u, 0xBCAC2E41u, "838ff24f7e8543a787a55a5d592c9517ce3b8b93", 0x1000000u, 0},
    {"xvs.16m",  RomRegionKind::Gfx, 0x400000u, 0xEA04A272u, "cd7c79037b5b4a39bef5156433e984dc4dc2c081", 0x1000000u, 1},
    {"xvs.18m",  RomRegionKind::Gfx, 0x400000u, 0xB0DEF86Au, "da3a6705ea7050fc5c2c10d33400ed67be9f455d", 0x1000000u, 2},
    {"xvs.20m",  RomRegionKind::Gfx, 0x400000u, 0x4B40FF9Fu, "9a981d442132efff09a27408d74646ba357c7357", 0x1000000u, 3},

    // Z80 Audio CPU ROMs (banked: xvs.01 -> 0x00000..0x07FFF + 0x10000..0x27FFF; xvs.02 -> 0x28000..0x47FFF)
    {"xvs.01",   RomRegionKind::Z80Audio, 0x020000u, 0x3999E93Au, "fefcff8a9a5c83df7655a16187cf9ba3e7efbb25", 0x00000u, 0},
    {"xvs.02",   RomRegionKind::Z80Audio, 0x020000u, 0x101BDEE9u, "75920e88bf46fcd33a7957777a1d799818ffb0d6", 0x28000u, 0},

    // QSound PCM Sample ROMs (4 MB total, loaded 16-bit word-swapped)
    {"xvs.11m",  RomRegionKind::QSoundSamples, 0x200000u, 0x9CADCDBCu, "64d3bd53b04daec84c9af4aa3ff010867b3d306d", 0x000000u, 0},
    {"xvs.12m",  RomRegionKind::QSoundSamples, 0x200000u, 0x7B11E460u, "a581c84acaaf0ce056841c15a6f36889e88be68d", 0x200000u, 0},

    // CPS-2 Encryption Key (20 bytes)
    {"xmvsf.key", RomRegionKind::Key, 0x000014u, 0xD5C07311u, "1b401ffc241436c4869486c174774b67e3bf3df8", 0x000000u, 0},
}};

[[nodiscard]] constexpr u32 rol32(u32 v, int bits) noexcept {
    return (v << bits) | (v >> (32 - bits));
}

class Sha1 {
public:
    void update(std::span<const u8> data) noexcept {
        for (u8 b : data) {
            block_[block_len_++] = b;
            total_bits_ += 8u;
            if (block_len_ == 64u) {
                compress(block_.data());
                block_len_ = 0;
            }
        }
    }

    [[nodiscard]] std::array<u8, 20> finalize() noexcept {
        block_[block_len_++] = 0x80u;
        if (block_len_ > 56u) {
            while (block_len_ < 64u) block_[block_len_++] = 0;
            compress(block_.data());
            block_len_ = 0;
        }
        while (block_len_ < 56u) block_[block_len_++] = 0;
        for (int i = 7; i >= 0; --i) {
            block_[block_len_++] = static_cast<u8>((total_bits_ >> (i * 8)) & 0xFFu);
        }
        compress(block_.data());

        std::array<u8, 20> out{};
        for (std::size_t i = 0; i < 5u; ++i) {
            write_be32(out.data() + i * 4u, h_[i]);
        }
        return out;
    }

private:
    void compress(const u8* blk) noexcept {
        u32 w[80];
        for (int i = 0; i < 16; ++i) {
            w[i] = read_be32(blk + i * 4);
        }
        for (int i = 16; i < 80; ++i) {
            w[i] = rol32(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
        }

        u32 a = h_[0], b = h_[1], c = h_[2], d = h_[3], e = h_[4];
        for (int i = 0; i < 80; ++i) {
            u32 f = 0, k = 0;
            if (i < 20) {
                f = (b & c) | ((~b) & d);
                k = 0x5A827999u;
            } else if (i < 40) {
                f = b ^ c ^ d;
                k = 0x6ED9EBA1u;
            } else if (i < 60) {
                f = (b & c) | (b & d) | (c & d);
                k = 0x8F1BBCDCu;
            } else {
                f = b ^ c ^ d;
                k = 0xCA62C1D6u;
            }
            const u32 tmp = rol32(a, 5) + f + e + k + w[i];
            e = d;
            d = c;
            c = rol32(b, 30);
            b = a;
            a = tmp;
        }
        h_[0] += a;
        h_[1] += b;
        h_[2] += c;
        h_[3] += d;
        h_[4] += e;
    }

    u32 h_[5] = {0x67452301u, 0xEFCDAB89u, 0x98BADCFEu, 0x10325476u, 0xC3D2E1F0u};
    std::array<u8, 64> block_{};
    std::size_t block_len_ = 0;
    u64 total_bits_ = 0;
};

} // namespace

std::span<const RomChipSpec> xmvsf_euro_961004_specs() noexcept {
    return kXmvsfEuro961004Specs;
}

u32 compute_crc32(std::span<const u8> data) noexcept {
    static const auto table = []() {
        std::array<u32, 256> t{};
        for (u32 i = 0; i < 256u; ++i) {
            u32 c = i;
            for (int k = 0; k < 8; ++k) {
                c = (c & 1u) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
            }
            t[i] = c;
        }
        return t;
    }();

    u32 crc = 0xFFFFFFFFu;
    for (u8 b : data) {
        crc = table[(crc ^ b) & 0xFFu] ^ (crc >> 8);
    }
    return crc ^ 0xFFFFFFFFu;
}

std::string compute_sha1_hex(std::span<const u8> data) {
    Sha1 sha;
    sha.update(data);
    const auto digest = sha.finalize();
    std::string hex;
    hex.resize(40);
    static constexpr char kHex[] = "0123456789abcdef";
    for (std::size_t i = 0; i < 20u; ++i) {
        hex[i * 2u + 0u] = kHex[(digest[i] >> 4) & 0x0Fu];
        hex[i * 2u + 1u] = kHex[digest[i] & 0x0Fu];
    }
    return hex;
}

bool read_binary_file(
    const std::filesystem::path& path,
    std::vector<u8>& out,
    std::string& error_out) {
    std::ifstream ifs(path, std::ios::binary | std::ios::ate);
    if (!ifs) {
        error_out = "cannot open file: " + path.string();
        return false;
    }
    const auto end_pos = ifs.tellg();
    if (end_pos < 0) {
        error_out = "cannot stat file size: " + path.string();
        return false;
    }
    out.resize(static_cast<std::size_t>(end_pos));
    ifs.seekg(0, std::ios::beg);
    if (!out.empty()) {
        ifs.read(reinterpret_cast<char*>(out.data()), static_cast<std::streamsize>(out.size()));
        if (!ifs) {
            error_out = "failed reading file: " + path.string();
            return false;
        }
    }
    return true;
}

bool write_binary_file(
    const std::filesystem::path& path,
    std::span<const u8> data,
    std::string& error_out) {
    if (path.has_parent_path()) {
        std::error_code ec;
        std::filesystem::create_directories(path.parent_path(), ec);
    }
    std::ofstream ofs(path, std::ios::binary);
    if (!ofs) {
        error_out = "cannot create file: " + path.string();
        return false;
    }
    if (!data.empty()) {
        ofs.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
        if (!ofs) {
            error_out = "failed writing file: " + path.string();
            return false;
        }
    }
    return true;
}

std::vector<ChipVerificationResult> verify_xmvsf_directory(const std::filesystem::path& rom_dir) {
    std::vector<ChipVerificationResult> results;
    const auto specs = xmvsf_euro_961004_specs();
    results.reserve(specs.size());

    std::vector<u8> buf;
    std::string err;
    for (const auto& spec : specs) {
        ChipVerificationResult r{};
        r.filename = spec.filename;
        r.region = spec.region;

        const auto p = rom_dir / spec.filename;
        if (std::filesystem::exists(p) && read_binary_file(p, buf, err)) {
            r.present = true;
            r.actual_size = buf.size();
            r.size_ok = (buf.size() == spec.expected_size);
            r.actual_crc32 = compute_crc32(buf);
            r.crc32_ok = (r.actual_crc32 == spec.expected_crc32);
            r.actual_sha1 = compute_sha1_hex(buf);
            r.sha1_ok = (r.actual_sha1 == spec.expected_sha1);
        }
        results.push_back(std::move(r));
    }
    return results;
}

} // namespace xmvsf::core
